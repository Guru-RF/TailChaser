/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
#include "system.h"
#include "admin.h"
#include "log.h"
#include "status.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- the helper ---- */

/* For the tests: a helper to run as it is, without sudo. Whoever can set this
 * program's environment already is the service's user, or root. */
static const char *helper_override(void)
{
    const char *h = getenv("TAILCHASER_HELPER");
    return h && *h ? h : NULL;
}

bool sys_available(void)
{
    const char *h = helper_override();
    if (h)
        return access(h, X_OK) == 0;
    return access(SYS_HELPER, X_OK) == 0 && access(SYS_SUDOERS, F_OK) == 0;
}

int sys_helper(const char *const *args, const char *in, size_t in_len, char **out)
{
    *out = NULL;
    const char *argv[12];
    int n = 0;
    const char *h = helper_override();
    if (h) {
        argv[n++] = h;
    } else {
        argv[n++] = "/usr/bin/sudo";
        argv[n++] = "-n";
        argv[n++] = SYS_HELPER;
    }
    for (int i = 0; args[i] && n < 11; i++)
        argv[n++] = args[i];
    argv[n] = NULL;

    int to[2], from[2];
    if (pipe2(to, O_CLOEXEC) != 0)
        return -1;
    if (pipe2(from, O_CLOEXEC) != 0) {
        close(to[0]);
        close(to[1]);
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(to[0]); close(to[1]); close(from[0]); close(from[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(to[0], 0);
        dup2(from[1], 1);
        dup2(from[1], 2);
        signal(SIGPIPE, SIG_DFL);
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(to[0]);
    close(from[1]);
    /* The helper reads all of its input before it says anything. */
    for (size_t off = 0; in && off < in_len;) {
        ssize_t w = write(to[1], in + off, in_len - off);
        if (w > 0) off += (size_t)w;
        else if (errno != EINTR) break;
    }
    close(to[1]);
    size_t cap = 4096, got = 0;
    char *buf = malloc(cap);
    while (buf) {
        if (got + 1 >= cap) {
            if (cap >= 256 * 1024)
                break;
            char *b = realloc(buf, cap *= 2);
            if (!b) break;
            buf = b;
        }
        ssize_t r = read(from[0], buf + got, cap - 1 - got);
        if (r > 0) got += (size_t)r;
        else if (r == 0 || errno != EINTR) break;
    }
    close(from[0]);
    if (buf) buf[got] = '\0';
    *out = buf;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* ---- what the setup pages ask, per program ---- */

#define REFLECTOR(call) \
    { "reflector", "domain", "Reflector: its DNS domain", "be.svx.link — this, or the address below", false, false, NULL }, \
    { "reflector", "host", "...or its address", "reflector.example.org:5300", false, false, NULL }, \
    { "reflector", "callsign", "Callsign on the reflector", call, true, false, NULL }, \
    { "reflector", "auth_key", "Reflector password", "only where the reflector still uses one; empty: a certificate", false, true, NULL }, \
    { "reflector", "default_tg", "Home talkgroup", "1745", true, false, NULL }
#define RADIO_TYPE \
    { "radio", "type", "Radio", "sa818: an SA818 module, programmed by this box. none: another radio, only its audio and its lines", \
      false, false, "sa818|none" }
#define IDENT \
    { "ident", "callsign", "Callsign sent in Morse", "ON0XXX", true, false, NULL }

static const setup_role_t SETUP[] = {
    { "simplex", "Simplex node", "One radio on one frequency, linked to a talkgroup.", true, {
        REFLECTOR("ON0XXX-S"), RADIO_TYPE,
        { "radio", "freq", "Frequency (MHz)", "145.4500", true, false, NULL },
        IDENT, { 0 } } },
    { "duplex", "Repeater", "Receiver and transmitter in one box, linked to a talkgroup.", true, {
        REFLECTOR("ON0XXX"), RADIO_TYPE,
        { "radio", "freq_rx", "Input frequency (MHz)", "431.2000", true, false, NULL },
        { "radio", "freq_tx", "Output frequency (MHz)", "438.8000", true, false, NULL },
        IDENT, { 0 } } },
    { "receiver", "Receive site", "The receiver of a split repeater. The transmit site connects to it.", true, {
        RADIO_TYPE,
        { "radio", "freq_rx", "Input frequency (MHz)", "431.2000", true, false, NULL },
        { "uplink", "auth_key", "Link key", "the same as [receiver] auth_key at the transmit site", false, true, NULL },
        { 0 } } },
    { "transmitter", "Transmit site", "The transmitter of a split repeater, with the repeater logic and the talkgroup link.", true, {
        REFLECTOR("ON0XXX"),
        { "receiver", "host", "Receive site: its address", "on0xxx-rx.example.org, or host:port", true, false, NULL },
        { "receiver", "auth_key", "Link key", "the receive site's [uplink] auth_key", false, true, NULL },
        RADIO_TYPE,
        { "radio", "freq_tx", "Output frequency (MHz)", "438.8000", true, false, NULL },
        IDENT, { 0 } } },
    { "sdrreceiver", "SDR receiver", "A receiver without a radio: it listens on a web SDR, for a repeater or node to vote with.", false, {
        { "sdr", "type", "Kind of web SDR", "", false, false, "openwebrx|kiwisdr|web888|ubersdr" },
        { "sdr", "url", "Its address", "https://sdr.example.org (kiwisdr, web888: http://host:8073)", true, false, NULL },
        { "sdr", "freq", "Frequency (MHz)", "431.2000 — a repeater: its input", true, false, NULL },
        { "uplink", "auth_key", "Link key", "the same as [receiver2] auth_key on the repeater", true, true, NULL },
        { 0 } } },
};

const setup_role_t *setup_role(const char *name)
{
    for (size_t i = 0; i < sizeof SETUP / sizeof SETUP[0]; i++)
        if (!strcmp(SETUP[i].role, name))
            return &SETUP[i];
    return NULL;
}

typedef struct { char *p; size_t len, cap; } sb_t;
static void sb(sb_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sb(sb_t *b, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n >= 0 && b->len + (size_t)n + 1 > b->cap) {
        size_t cap = (b->len + (size_t)n + 1) * 2;
        char *p = realloc(b->p, cap);
        if (p) { b->p = p; b->cap = cap; }
    }
    if (n >= 0 && b->p && b->len + (size_t)n + 1 <= b->cap) {
        vsnprintf(b->p + b->len, (size_t)n + 1, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

/* JSON string contents: what is here is ours or a log text. */
static void sb_str(sb_t *b, const char *s)
{
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') sb(b, "\\%c", c);
        else if (c == '\n') sb(b, "\\n");
        else if (c < 0x20) sb(b, "\\u%04x", c);
        else sb(b, "%c", c);
    }
}

char *setup_json(bool (*has_conf)(const char *role, void *ctx), void *ctx, const char *failed)
{
    sb_t b = { 0 };
    sb(&b, "{\"failed\":\"");
    sb_str(&b, failed ? failed : "");
    sb(&b, "\",\"audio\":[[\"wm8960\",\"WM8960 audio HAT\"],[\"tlv320\",\"TI TLV320AIC32x4 module (audiosense-pi)\"],"
           "[\"none\",\"another sound card that works by itself (USB)\"]],\"roles\":[");
    for (size_t i = 0; i < sizeof SETUP / sizeof SETUP[0]; i++) {
        const setup_role_t *r = &SETUP[i];
        sb(&b, "%s{\"role\":\"%s\",\"title\":\"", i ? "," : "", r->role);
        sb_str(&b, r->title);
        sb(&b, "\",\"what\":\"");
        sb_str(&b, r->what);
        sb(&b, "\",\"sound\":%s,\"has_conf\":%s,\"fields\":[", r->sound ? "true" : "false",
           has_conf && has_conf(r->role, ctx) ? "true" : "false");
        for (const setup_field_t *f = r->fields; f->section; f++) {
            sb(&b, "%s{\"name\":\"%s.%s\",\"label\":\"", f == r->fields ? "" : ",", f->section, f->key);
            sb_str(&b, f->label);
            sb(&b, "\",\"hint\":\"");
            sb_str(&b, f->hint);
            sb(&b, "\",\"required\":%s,\"secret\":%s,\"choices\":\"%s\"}", f->required ? "true" : "false",
               f->secret ? "true" : "false", f->choices ? f->choices : "");
        }
        sb(&b, "]}");
    }
    sb(&b, "]}\n");
    return b.p;
}

bool setup_value_ok(const char *v)
{
    if (strlen(v) > 400)
        return false;
    for (; *v; v++)
        if ((unsigned char)*v < 0x20 || *v == 0x7f || *v == '"')
            return false;
    return true;
}

/* Does this line set `key`? "key = ...", or the same commented out as the
 * examples have it: "#key = ...". */
static bool line_has_key(const char *s, size_t len, const char *key)
{
    size_t i = 0, kl = strlen(key);
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i < len && s[i] == '#') i++;
    if (len - i <= kl || strncmp(s + i, key, kl) != 0)
        return false;
    i += kl;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    return i < len && s[i] == '=';
}

char *setup_conf_set(const char *text, const char *section, const char *key, const char *value)
{
    /* a '#' or ';' after a blank would start a comment: such a value is quoted */
    bool quote = strchr(value, '#') || strchr(value, ';') || value[0] == ' ' ||
                 (value[0] && value[strlen(value) - 1] == ' ');
    char line[640];
    snprintf(line, sizeof line, "%-13s = %s%s%s\n", key, quote ? "\"" : "", value, quote ? "\"" : "");
    char head[48];
    snprintf(head, sizeof head, "[%s]", section);

    sb_t b = { 0 };
    bool in = false, seen = false, done = false;
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        const char *s = p;
        size_t sl = len;
        while (sl && (*s == ' ' || *s == '\t')) { s++; sl--; }
        if (sl && *s == '[') {
            if (in && !done) {                  /* the section ends without the key: add it */
                sb(&b, "%s", line);
                done = true;
            }
            in = sl >= strlen(head) && !strncasecmp(s, head, strlen(head));
            seen = seen || in;
        } else if (in && !done && line_has_key(p, len, key)) {
            sb(&b, "%s", line);
            done = true;
            p = nl ? nl + 1 : p + len;
            continue;
        }
        sb(&b, "%.*s\n", (int)len, p);
        p = nl ? nl + 1 : p + len;
    }
    if (!done) {
        if (!seen || !in)
            sb(&b, "\n%s\n", head);
        sb(&b, "%s", line);
    }
    return b.p;
}

/* ---- the setup program ---- */

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void usage(const char *argv0)
{
    fprintf(stderr,
            "TailChaser-Setup " TAILCHASER_VERSION " — the first setup of a box, in a browser\n"
            "usage: %s [-p port] [-b address] [-s state file] [-d config directory] [-x program directory]\n"
            "  -p  the port of the pages (8080): http://<this box>:8080/admin\n"
            "  -b  the address to listen on (0.0.0.0)\n"
            "  -s  where the admin password is kept (/var/lib/tailchaser/admin-setup.conf)\n"
            "  -d  where the configuration files and their examples are (/etc/tailchaser)\n"
            "  -x  where the five programs are (next to this one)\n"
            "It serves the admin pages until one of the five programs is chosen and set up\n"
            "there. It has no radio: it never keys a transmitter.\n", argv0);
}

int tailchaser_setup_main(int argc, char **argv)
{
    int port = 8080, opt;
    const char *bind_addr = "0.0.0.0", *state = "/var/lib/tailchaser/admin-setup.conf";
    const char *confdir = "/etc/tailchaser", *bindir = NULL;
    while ((opt = getopt(argc, argv, "p:b:s:d:x:h")) != -1) {
        switch (opt) {
        case 'p': port = atoi(optarg); break;
        case 'b': bind_addr = optarg; break;
        case 's': state = optarg; break;
        case 'd': confdir = optarg; break;
        case 'x': bindir = optarg; break;
        case 'h': usage(argv[0]); return 0;
        default:  usage(argv[0]); return 2;
        }
    }
    if (port < 1 || port > 65535) {
        usage(argv[0]);
        return 2;
    }
    log_set_level(LOG_INFO);
    umask(0077);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    char self[300] = "", dir[300];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    self[n > 0 ? n : 0] = '\0';
    if (!bindir) {
        snprintf(dir, sizeof dir, "%s", self[0] ? dirname(self) : "/usr/local/sbin");
        bindir = dir;
    }
    log_info("tailchaser-setup %s starting — this box is not set up yet", TAILCHASER_VERSION);
    if (!sys_available())
        log_warn("setup: the helper is not installed (%s, %s) — the pages can show, but not set anything up",
                 SYS_HELPER, SYS_SUDOERS);

    status_t *status = status_new(bind_addr, port);
    if (!status || !status_serving(status)) {
        log_error("setup: cannot serve the pages on port %d", port);
        status_free(status);
        return 1;
    }
    admin_t *admin = admin_new(state, "", "setup", "/proc/self/exe");
    if (!admin) {
        status_free(status);
        return 1;
    }
    admin_set_setup(admin, confdir, bindir);
    status_set_admin(status, admin);
    status_set_home(status, "/admin");
    {
        status_snapshot_t *d = status_lock(status);
        snprintf(d->role, sizeof d->role, "setup");
        snprintf(d->title, sizeof d->title, "not set up yet");
        snprintf(d->version, sizeof d->version, "%s", TAILCHASER_VERSION);
        d->started = time(NULL);
        status_unlock(status);
    }
    log_info("setup: open http://<this box>:%d/admin — admin / admin, from the local network", port);
    while (!g_stop)
        poll(NULL, 0, 500);
    log_info("tailchaser-setup stopping");
    status_free(status);
    admin_free(admin);
    return 0;
}
