/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* subaudiotest — the data frame under the voice by itself (docs/SUBAUDIO.md,
 * and docs/SUBAUDIO-INPUT.md for the frame a user's radio sends).
 *
 *   subaudiotest selftest          the format against the documents' frames,
 *                                  the modulator against the receiver below,
 *                                  and the program's own receiver
 *   subaudiotest decode FILE.wav   every frame in a recording (16 kHz, the
 *                                  first channel), one line each
 *   subaudiotest listen FILE.wav   the same with the program's own receiver
 *                                  (src/subaudio.c), as a node hears its input
 *   subaudiotest make OUT.wav call=ON4XXX [mw=5000] [type=1] [fw=1.2.3] ...
 *                                  a station's transmission as a node's
 *                                  receiver gives it: see usage()
 *   subaudiotest band FILE.wav LO HI [FROM TO]
 *                                  how much lies from LO to HI Hz, in dBFS,
 *                                  in the seconds FROM..TO
 *   subaudiotest measure           frames taken by the program's receiver, of
 *                                  100 sent, in noise and with a CTCSS tone
 *   subaudiotest bench             what the receiver costs for 20 ms of audio
 *
 * The receiver below is written from the documents (it is SmartSPOT's test
 * receiver, brought over, with the station's frame added); the program's own
 * one, for the input, is in src/subaudio.c. */
#define _POSIX_C_SOURCE 200809L
#include <complex.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/subaudio.h"
#include "../src/wav.h"

#define RATE   16000
#define SPS    512                              /* samples in a symbol at 16 kHz */
#define LOOKS  16                               /* places in a symbol where one may be */
#define HOP    (SPS / LOOKS)
#define SPAN   12
#define TAPS   (SPAN * SPS + 1)
#define SYNC   0x7C5BC622u

/* ================= a receiver, from the document ================= */

typedef struct {
    long     at;                    /* the sample where the sync word is */
    bool     station;               /* version 1, a station about itself */
    int      kind;                  /* ...0: who and what; 1: where */
    double   lat, lon;
    int      ambiguity;
    int      power_mw, type, fw[3], more;
    bool     has_radio;
    int      mode, flags;
    char     call[10], remote[10];
    bool     has_tg, has_report, has_remote;
    uint32_t tg;
    int      report;
    int      mended;                /* bits the code put right */
} heard_t;

static double rx_pulse(double t)
{
    const double a = 0.25;
    if (fabs(t) < 1e-9) return 1 - a + 4 * a / M_PI;
    if (fabs(fabs(t) - 1 / (4 * a)) < 1e-9)
        return a / sqrt(2) * ((1 + 2 / M_PI) * sin(M_PI / (4 * a)) + (1 - 2 / M_PI) * cos(M_PI / (4 * a)));
    return (sin(M_PI * t * (1 - a)) + 4 * a * t * cos(M_PI * t * (1 + a))) / (M_PI * t * (1 - 16 * a * a * t * t));
}

/* The 24 bits of a word: its 11 check bits by a shift register that divides, and the parity. */
static uint32_t rx_golay(unsigned w)
{
    unsigned reg = 0;
    for (int b = 11; b >= 0; b--) {
        unsigned in = (w >> b & 1) ^ (reg >> 10 & 1);
        reg = (reg << 1) & 0x7FF;
        if (in) reg ^= 0x475;                   /* the polynomial without its x^11 */
    }
    uint32_t c = (uint32_t)w << 11 | reg;
    return c << 1 | (uint32_t)(__builtin_popcount(c) & 1);
}
static uint32_t rx_code[4096];
static int rx_mend(uint32_t got, int *mended)
{
    for (int w = 0; w < 4096; w++) {
        int d = __builtin_popcount(rx_code[w] ^ got);
        if (d <= 3) { *mended += d; return w; }
    }
    return -1;
}
static uint16_t rx_crc(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFF;
    for (int i = 0; i < n; i++)
        for (int b = 7; b >= 0; b--) {
            int top = (c >> 15) ^ (p[i] >> b & 1);
            c = (uint16_t)(c << 1);
            if (top) c ^= 0x1021;
        }
    return c;
}
static void rx_call(const uint8_t *p, char to[10])
{
    static const char A[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/-?";
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) v = v << 8 | p[i];
    for (int i = 8; i >= 0; i--) { to[i] = A[v % 40]; v /= 40; }
    to[9] = '\0';
    for (int i = 8; i >= 0 && to[i] == ' '; i--) to[i] = '\0';
}

static float           rx_h[TAPS];
static float complex  *rx_y;
static long            rx_n;
static uint8_t         rx_pn[24 * 13];

static void rx_init(void)
{
    for (int i = 0; i < TAPS; i++) rx_h[i] = (float)rx_pulse((double)i / SPS - SPAN / 2.0);
    for (int w = 0; w < 4096; w++) rx_code[w] = rx_golay((unsigned)w);
    unsigned reg = 0x1FF;
    for (int i = 0; i < (int)sizeof rx_pn; i++) {
        rx_pn[i] = reg & 1;
        reg = reg >> 1 | ((reg ^ reg >> 5) & 1) << 8;
    }
}

static void rx_filter(const int16_t *x, long n)
{
    float complex *z = malloc((size_t)(n > 0 ? n : 1) * sizeof *z);
    for (long i = 0; i < n; i++)            /* 280 Hz: 7 turns in 400 samples */
        z[i] = x[i] * cexpf(-I * (float)(2 * M_PI * 280.0 * (double)(i % 400) / RATE));
    free(rx_y);
    rx_n = n > TAPS ? (n - TAPS) / HOP : 0;
    rx_y = malloc((size_t)(rx_n + 1) * sizeof *rx_y);
    for (long m = 0; m < rx_n; m++) {
        float complex s = 0;
        const float complex *p = z + m * HOP;
        for (int j = 0; j < TAPS; j++) s += p[j] * rx_h[j];
        rx_y[m] = s;
    }
    free(z);
}

static float complex rx_turn(long m) { return rx_y[m] * conjf(rx_y[m - LOOKS]); }
static int rx_dibit(float complex d)
{
    static const int OF[4] = { 0, 1, 3, 2 };    /* +45, +135, -135, -45 degrees: 00, 01, 11, 10 */
    double a = carg(d);
    if (a < 0) a += 2 * M_PI;
    return OF[(int)(a / (M_PI / 2)) & 3];
}

static double rx_sync(long m, float complex *sum)
{
    static const double DEG[4] = { 45, 135, -45, -135 };
    float complex s = 0;
    double all = 1e-9;
    for (int i = 0; i < 16; i++) {
        float complex d = rx_turn(m + (long)i * LOOKS);
        s += d * cexpf(-I * (float)(DEG[SYNC >> (30 - 2 * i) & 3] * M_PI / 180));
        all += cabsf(d);
    }
    if (sum) *sum = s;
    return cabsf(s) / all;
}

static bool rx_frame(long m, heard_t *h)
{
    float complex ref;
    uint8_t bit[24 * 13];
    if (m + (16 + 12) * LOOKS >= rx_n) return false;
    rx_sync(m, &ref);
    ref = conjf(ref) / cabsf(ref);
    memset(h, 0, sizeof *h);
    long at = m + 16 * LOOKS;
    for (int s = 0; s < 12; s++) {
        int d = rx_dibit(rx_turn(at + (long)s * LOOKS) * ref);
        bit[2 * s] = (uint8_t)(d >> 1) ^ rx_pn[2 * s];
        bit[2 * s + 1] = (uint8_t)(d & 1) ^ rx_pn[2 * s + 1];
    }
    uint32_t got = 0;
    for (int b = 0; b < 24; b++) got = got << 1 | bit[b];
    int head = rx_mend(got, &h->mended);
    if (head < 0 || head >> 10 > 1) return false;
    int bytes, words;
    if (head >> 10 == 1) {          /* docs/SUBAUDIO-INPUT.md: a kind, and how many words */
        h->kind = head >> 7 & 7;
        words = 6 + 2 * (head >> 5 & 3);
        if (h->kind > 1 || (h->kind == 1 && words != 10)) return false;
        h->station = true;
        bytes = words * 3 / 2;
    } else {
        h->mode = head >> 7 & 7;
        h->has_tg = head >> 6 & 1; h->has_report = head >> 5 & 1; h->has_remote = head >> 4 & 1;
        h->flags = head & 0xF;
        bytes = 6 + 3 * h->has_tg + h->has_report + 6 * h->has_remote + 2;
        words = (bytes * 8 + 11) / 12;
    }
    if (at + (long)(12 + 12 * words) * LOOKS >= rx_n) return false;
    for (int s = 12; s < 12 + 12 * words; s++) {
        int d = rx_dibit(rx_turn(at + (long)s * LOOKS) * ref);
        bit[2 * s] = (uint8_t)(d >> 1) ^ rx_pn[2 * s];
        bit[2 * s + 1] = (uint8_t)(d & 1) ^ rx_pn[2 * s + 1];
    }
    uint8_t body[2 + 20] = { (uint8_t)(head >> 8), (uint8_t)head };
    for (int k = 0; k < words; k++) {
        got = 0;
        for (int b = 0; b < 24; b++) got = got << 1 | bit[24 + b * words + k];
        int w = rx_mend(got, &h->mended);
        if (w < 0) return false;
        for (int b = 0; b < 12; b++) {
            int to = 16 + 12 * k + b;
            if (to < (2 + bytes) * 8 && (w >> (11 - b) & 1)) body[to / 8] |= (uint8_t)(0x80 >> to % 8);
        }
    }
    if (rx_crc(body, bytes) != (body[bytes] << 8 | body[bytes + 1])) return false;
    const uint8_t *p = body + 2;
    rx_call(p, h->call); p += 6;
    if (h->station && h->kind == 1) {       /* where: 24 bits of 90 degrees, 24 bits of 180, one byte more */
        long lat = (long)p[0] << 16 | (long)p[1] << 8 | p[2], lon = (long)p[3] << 16 | (long)p[4] << 8 | p[5];
        if (lat >= 0x800000) lat -= 0x1000000;
        if (lon >= 0x800000) lon -= 0x1000000;
        if (!lat && !lon) return false;
        h->lat = (double)lat * 90.0 / 8388608.0;
        h->lon = (double)lon * 180.0 / 8388608.0;
        h->ambiguity = (p[6] & 7) > 4 ? 4 : p[6] & 7;
        h->at = m * HOP + TAPS / 2;
        return true;
    }
    if (h->station) {
        static const int UNIT[4] = { 10, 100, 1000, 10000 };
        h->power_mw = (p[0] & 63) * UNIT[p[0] >> 6];
        if (bytes - 2 >= 10) {
            h->has_radio = true;
            h->type = p[1];
            h->fw[0] = p[2] >> 3; h->fw[1] = (p[2] & 7) << 2 | p[3] >> 6; h->fw[2] = p[3] & 63;
            h->more = bytes - 2 - 10;
        }
        h->at = m * HOP + TAPS / 2;
        return true;
    }
    if (h->has_tg) { h->tg = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; p += 3; }
    if (h->has_report) h->report = *p++;
    if (h->has_remote) rx_call(p, h->remote);
    h->at = m * HOP + TAPS / 2;
    return true;
}

static int receive(const int16_t *x, long n, heard_t *to, int room)
{
    int got = 0;
    rx_filter(x, n);
    for (long m = LOOKS; m + 17 * LOOKS < rx_n && got < room; m++) {
        if (rx_sync(m, NULL) < 0.75) continue;
        long best = m;
        for (long k = m + 1; k < m + LOOKS && k + 17 * LOOKS < rx_n; k++)
            if (rx_sync(k, NULL) > rx_sync(best, NULL)) best = k;
        if (rx_frame(best, &to[got])) { got++; m = best + 28 * LOOKS; }
        else m = best + LOOKS / 2;
    }
    return got;
}

static void flagtext(int f, char out[5])
{
    out[0] = f & SUBAUDIO_F_CLIP ? 'X' : '-';
    out[1] = f & SUBAUDIO_F_OFFFREQ ? 'F' : '-';
    out[2] = f & SUBAUDIO_F_WIDE ? 'W' : '-';
    out[3] = f & SUBAUDIO_F_REPEATER ? 'P' : '-';
    out[4] = '\0';
}

/* ================= the self-test ================= */

static int failed;
static void check(bool ok, const char *what)
{
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failed++;
}

/* How much of p lies from lo to hi Hz, in dBFS (RMS): a look every Hz. */
static double band_db(const int16_t *p, long n, double lo, double hi)
{
    double sum = 0;
    for (double hz = lo; hz <= hi; hz += 1.0) {
        double re = 0, im = 0, c = 1, s = 0, dc = cos(2 * M_PI * hz / RATE), ds = sin(2 * M_PI * hz / RATE);
        for (long i = 0; i < n; i++) {
            double w = 0.5 - 0.5 * cos(2 * M_PI * (i + 0.5) / n), t = c * dc - s * ds;
            re += p[i] * w * c;
            im -= p[i] * w * s;
            s = s * dc + c * ds;
            c = t;
        }
        sum += 2 * (re * re + im * im) / (0.375 * n * RATE);
    }
    return 10 * log10(sum / (32768.0 * 32768.0) + 1e-12);
}

static const char *symbols(const subaudio_info_t *in)
{
    static char s[SUBAUDIO_SYMS_MAX + 1];
    uint8_t d[SUBAUDIO_SYMS_MAX];
    subaudio_wire_t w;
    subaudio_wire(in, &w);
    int n = subaudio_frame(&w, d);
    for (int i = 0; i < n; i++) s[i] = (char)('0' + d[i]);
    s[n] = '\0';
    return s;
}

/* `secs` of frames alone, as a transmission that began at 0. */
static long frames_of(const subaudio_info_t *in, float level_db, int secs, int16_t *to)
{
    subaudio_enc_t e;
    subaudio_wire_t w;
    subaudio_wire(in, &w);
    long n = (long)secs * RATE;
    memset(to, 0, sizeof(int16_t) * (size_t)n);
    if (!subaudio_enc_init(&e, RATE, level_db)) return 0;
    for (long i = 0; i < n; i += 320) subaudio_enc_add(&e, to + i, 320, 1, &w);
    subaudio_enc_free(&e);
    return n;
}

static bool same(const heard_t *h, const subaudio_info_t *in)
{
    return !strcmp(h->call, in->call) && h->mode == in->mode && h->has_tg == in->has_tg &&
           (!in->has_tg || h->tg == in->tg) && h->has_report == in->has_report &&
           (!in->has_report || h->report == in->report) && !strcmp(h->remote, in->remote) && h->flags == in->flags;
}

/* ================= a station's transmission, as a node's receiver gives it ================= */

static uint64_t rnd_state = 0x9E3779B97F4A7C15ull;
static double rnd(void)                         /* 0..1, not 0 */
{
    rnd_state ^= rnd_state >> 12;
    rnd_state ^= rnd_state << 25;
    rnd_state ^= rnd_state >> 27;
    return ((double)((rnd_state * 0x2545F4914F6CDD1Dull) >> 11) + 1.0) / 9007199254740993.0;
}
static double gauss(void) { return sqrt(-2.0 * log(rnd())) * cos(2 * M_PI * rnd()); }

/* A crude talker (the one of tests/e2e_simplex.py): a glottal pulse train with a wandering pitch, through two
 * formants, in syllables. Its second harmonic passes through 250..300 Hz all the time. `db`: its RMS while it
 * talks, dBFS. */
static void voice_like(int16_t *to, long n, double db)
{
    double res[2][4], phase = 0, sum = 0;
    double *raw = malloc(sizeof(double) * (size_t)n);
    const double fc[2] = { 700, 1250 }, bw[2] = { 110, 140 };
    for (int k = 0; k < 2; k++) {
        double r = exp(-M_PI * bw[k] / RATE);
        res[k][0] = 2 * r * cos(2 * M_PI * fc[k] / RATE); res[k][1] = -r * r; res[k][2] = res[k][3] = 0;
    }
    for (long i = 0; i < n; i++) {
        double t = (double)i / RATE, x = 0, y = 0;
        phase += (125 + 28 * sin(2 * M_PI * 0.7 * t) + 9 * sin(2 * M_PI * 2.3 * t)) / RATE;
        if (phase >= 1) { phase -= 1; x = 1; }
        for (int k = 0; k < 2; k++) {
            double v = x + res[k][0] * res[k][2] + res[k][1] * res[k][3];
            res[k][3] = res[k][2]; res[k][2] = v;
            y += v;
        }
        double env = sin(2 * M_PI * 1.6 * t);
        raw[i] = 0.12 * y * sqrt(env > 0 ? env : 0) + 0.002 * gauss();
        sum += raw[i] * raw[i];
    }
    /* it talks half of the time */
    double amp = 32768.0 * pow(10.0, db / 20.0) / sqrt(2.0 * sum / (double)n + 1e-12);
    for (long i = 0; i < n; i++) {
        double v = amp * raw[i];
        to[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrint(v));
    }
    free(raw);
}

/* A fourth-order Butterworth high-pass at 300 Hz: what an ordinary radio has before its speaker. */
static void speaker_highpass(double *x, long n)
{
    const double q[2] = { 0.54119610, 1.30656296 }, w = 2 * M_PI * 300.0 / RATE;
    for (int k = 0; k < 2; k++) {
        double al = sin(w) / (2 * q[k]), a0 = 1 + al, b0 = (1 + cos(w)) / 2 / a0, b1 = -(1 + cos(w)) / a0,
               a1 = -2 * cos(w) / a0, a2 = (1 - al) / a0, z1 = 0, z2 = 0;
        for (long i = 0; i < n; i++) {
            double y = b0 * x[i] + z1;
            z1 = b1 * x[i] - a1 * y + z2;
            z2 = b0 * x[i] - a2 * y;
            x[i] = y;
        }
    }
}

typedef struct {
    subaudio_wire_t wire;           /* what the frames say */
    bool        where;              /* every second frame is `wire2`: the station's position */
    subaudio_wire_t wire2;
    bool        data;               /* false: no frame at all */
    double      level_db;           /* the RMS of the data, dBFS */
    const int16_t *voice;           /* speech to put it under, or NULL */
    long        voice_n;
    double      voice_db;           /* no `voice`: a made-up talker at this level; 0: silence */
    bool        raw_voice;          /* the radio does not take its voice out of 260..300 Hz (as it has to) */
    double      ctcss_hz, ctcss_db; /* 0 Hz: no tone */
    double      noise_db;           /* white noise over the whole band, dBFS; 0: none */
    bool        speaker;            /* the radio's own 300 Hz high-pass over all of it */
} air_t;

/* n samples: the voice (through the high-pass every transmitter of this format has), the frames, a CTCSS tone,
 * the noise of the path, and the receiver's own high-pass. */
static void make_air(const air_t *a, int16_t *to, long n)
{
    memset(to, 0, sizeof(int16_t) * (size_t)n);
    if (a->voice)
        for (long i = 0; i < n; i++) to[i] = a->voice[i % a->voice_n];
    else if (a->voice_db < 0)
        voice_like(to, n, a->voice_db);
    if (!a->raw_voice) {
        subaudio_clear_t c;
        subaudio_clear_init(&c, RATE);
        subaudio_clear_reset(&c);
        subaudio_clear_run(&c, to, (int)n, 1);
    }
    if (a->data) {
        subaudio_enc_t e;
        if (subaudio_enc_init(&e, RATE, (float)a->level_db)) {
            for (long i = 0; i < n; i += 320)   /* the first frame says who, the next where, and so on */
                subaudio_enc_add(&e, to + i, n - i < 320 ? (int)(n - i) : 320, 1,
                                 a->where && (e.frames & 1) ? &a->wire2 : &a->wire);
            subaudio_enc_free(&e);
        }
    }
    double *x = malloc(sizeof(double) * (size_t)n);
    double tone = a->ctcss_hz > 0 ? 32768.0 * sqrt(2.0) * pow(10.0, a->ctcss_db / 20.0) : 0;
    double noise = a->noise_db < 0 ? 32768.0 * pow(10.0, a->noise_db / 20.0) : 0;
    for (long i = 0; i < n; i++)
        x[i] = to[i] + tone * sin(2 * M_PI * a->ctcss_hz * (double)i / RATE) + (noise > 0 ? noise * gauss() : 0);
    if (a->speaker)
        speaker_highpass(x, n);
    for (long i = 0; i < n; i++)
        to[i] = (int16_t)(x[i] > 32767 ? 32767 : x[i] < -32768 ? -32768 : lrint(x[i]));
    free(x);
}

/* The program's own receiver over n samples, 20 ms at a time. */
static int listen_to(const int16_t *x, long n, subaudio_heard_t *to, long *at, int room)
{
    subaudio_dec_t *d = subaudio_dec_new(RATE);
    int got = 0;
    if (!d) return 0;
    for (long i = 0; i + 320 <= n && got < room; i += 320)
        if (subaudio_dec_run(d, x + i, 320, &to[got])) {
            if (at) at[got] = i + 320;
            got++;
        }
    subaudio_dec_free(d);
    return got;
}

static bool same_station(const subaudio_station_t *a, const subaudio_station_t *b)
{
    return !strcmp(a->call, b->call) && a->power_mw == b->power_mw && a->has_radio == b->has_radio &&
           (!a->has_radio || (a->type == b->type && a->fw_major == b->fw_major && a->fw_minor == b->fw_minor &&
                              a->fw_patch == b->fw_patch && a->more == b->more && !memcmp(a->extra, b->extra, a->more)));
}

/* How many of the frames in `secs` of such a transmission the program's receiver takes, and how many it gets wrong. */
static int taken(air_t *a, const subaudio_station_t *st, int secs, int *sent, int *wrong, double *level)
{
    static subaudio_heard_t h[256];
    long n = (long)secs * RATE;
    int16_t *air = malloc(sizeof(int16_t) * (size_t)n);
    uint8_t d[SUBAUDIO_SYMS_MAX];
    subaudio_station_wire(st, &a->wire);
    a->data = true;
    make_air(a, air, n);
    /* a frame every: its symbols, the 12 of the last pulse, a second */
    double every = (subaudio_frame(&a->wire, d) - 1 + SUBAUDIO_SPAN) * 0.032 + 1.0 + 1.0 / RATE;
    *sent = (int)((secs - 0.3 + 1.0) / every);
    int got = listen_to(air, n, h, NULL, 256), good = 0;
    *wrong = 0;
    if (level) *level = 0;
    for (int i = 0; i < got; i++) {
        if (h[i].station && same_station(&h[i].st, st)) good++;
        else (*wrong)++;
        if (level) *level += h[i].level_db / got;
    }
    free(air);
    return good;
}


static const subaudio_station_t PORTA = { .call = "ON4XXX", .power_mw = 5000, .has_radio = true,
                                          .type = SUBAUDIO_TYPE_PORTARF, .fw_major = 1, .fw_minor = 2, .fw_patch = 3 };

static int measure(void)
{
    const int secs = 550;                           /* 100 frames of 128 symbols */
    int sent, wrong;
    double lvl;
    puts("frames the program's receiver took, of those sent: ON4XXX, PortaRF, 1.2.3, 5 W (4.1 s a frame)");
    puts("\nthe data at -30 dBFS, in white noise; the figure is the data over the noise in its own 39 Hz");
    for (int with = 0; with < 4; with++) {
        printf("  %s\n", with == 0 ? "the frames alone" : with == 1 ? "under a talker at -16 dBFS" :
               with == 2 ? "under the talker, with a CTCSS tone of 254.1 Hz at -18 dBFS (12 dB over the data)" :
               "the same, after a radio's 300 Hz high-pass (its speaker output)");
        for (double snr = 16; snr >= 3; snr -= (snr > 11 ? 2 : 1)) {
            air_t a = { .level_db = -30, .noise_db = -30 - snr + 10 * log10(8000.0 / 39.0625),
                        .voice_db = with >= 1 ? -16 : 0, .ctcss_hz = with >= 2 ? 254.1 : 0, .ctcss_db = -18,
                        .speaker = with == 3 };
            int good = taken(&a, &PORTA, secs, &sent, &wrong, &lvl);
            printf("    %4.0f dB (noise %.1f dBFS): %3d of %d, %d wrong, heard at %.1f dBFS\n", snr, a.noise_db, good,
                   sent, wrong, lvl);
        }
    }
    puts("\nno noise, under the talker at -16 dBFS: the level of the data");
    for (double level = -20; level >= -60; level -= 5) {
        air_t a = { .level_db = level, .voice_db = -16 };
        int good = taken(&a, &PORTA, secs, &sent, &wrong, &lvl);
        printf("    %4.0f dBFS: %3d of %d, %d wrong, heard at %.1f dBFS\n", level, good, sent, wrong, lvl);
    }
    puts("\na CTCSS tone next to it, the data at -30 dBFS, noise 12 dB under the data, under the talker");
    const double tones[] = { 67.0, 88.5, 131.8, 250.3, 254.1 };
    for (int t = 0; t < 5; t++)
        for (double db = -18; db >= -30; db -= 12) {
            air_t a = { .level_db = -30, .voice_db = -16, .noise_db = -42 + 10 * log10(8000.0 / 39.0625),
                        .ctcss_hz = tones[t], .ctcss_db = db == -18 ? -18 : -6 };
            int good = taken(&a, &PORTA, secs, &sent, &wrong, &lvl);
            printf("    %5.1f Hz at %3.0f dBFS: %3d of %d, %d wrong\n", tones[t], a.ctcss_db, good, sent, wrong);
        }
    puts("\na transmitter that leaves its voice in 260..300 Hz (not as the format asks), no noise");
    for (double level = -20; level >= -40; level -= 10) {
        air_t a = { .level_db = level, .voice_db = -16, .raw_voice = true };
        int good = taken(&a, &PORTA, secs, &sent, &wrong, &lvl);
        printf("    the data at %3.0f dBFS: %3d of %d, %d wrong\n", level, good, sent, wrong);
    }
    puts("\nno frame at all: 20 minutes of the talker with a tone, and 20 minutes of noise at -20 dBFS");
    for (int k = 0; k < 2; k++) {
        static subaudio_heard_t h[16];
        long n = 1200L * RATE;
        int16_t *air = malloc(sizeof(int16_t) * (size_t)n);
        air_t a = { .voice_db = k ? 0 : -16, .raw_voice = true, .ctcss_hz = k ? 0 : 254.1, .ctcss_db = -18,
                    .noise_db = k ? -20 : -50 };
        make_air(&a, air, n);
        printf("    %s: %d frames\n", k ? "noise" : "talker and tone", listen_to(air, n, h, NULL, 16));
        free(air);
    }
    return 0;
}

static int bench(void)
{
    const long n = 600L * RATE;
    int16_t *air = malloc(sizeof(int16_t) * (size_t)n);
    static subaudio_heard_t h[256];
    air_t a = { .level_db = -30, .voice_db = -16, .noise_db = -40, .ctcss_hz = 131.8, .ctcss_db = -20, .data = true };
    subaudio_station_wire(&PORTA, &a.wire);
    make_air(&a, air, n);
    struct timespec t0, t1;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t0);
    int got = listen_to(air, n, h, NULL, 256);
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t1);
    double s = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    printf("the receiver over 10 minutes of a station (%d frames): %.3f s of this processor, %.1f microseconds for "
           "20 ms of audio, %.3f %% of one core\n", got, s, s / (double)(n / 320) * 1e6, s / 600.0 * 100.0);
    a.data = false; a.voice_db = 0; a.ctcss_hz = 0; a.noise_db = -20;
    make_air(&a, air, n);
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t0);
    got = listen_to(air, n, h, NULL, 256);
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t1);
    s = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
    printf("the receiver over 10 minutes of noise (%d frames): %.3f s, %.1f microseconds for 20 ms of audio\n", got, s,
           s / (double)(n / 320) * 1e6);
    free(air);
    return 0;
}

static int selftest(void)
{
    static int16_t air[RATE * 24];
    static const subaudio_info_t FULL = { .call = "OR7F", .mode = SUBAUDIO_SVXLINK, .has_tg = true, .tg = 26,
                                          .has_report = true, .report = 0x09, .remote = "ON6URE" };
    static const subaudio_info_t BARE = { .call = "OR7F", .mode = SUBAUDIO_IDLE };
    static const subaudio_info_t DMR  = { .call = "ON6URE/P", .mode = SUBAUDIO_DMR, .has_tg = true, .tg = 2062 };
    char back[10], what[200];

    puts("subaudio: the format");
    check(subaudio_call_pack("OR7F") == 0x5C3765A70000ull && subaudio_call_pack("ON6URE") == 0x5B9E39548200ull &&
          subaudio_call_pack("on6ure/p") == 0x5B9E39556BC0ull, "a callsign is nine characters to the base of 40");
    subaudio_call_unpack(subaudio_call_pack("DL1ABC-10"), back);
    check(!strcmp(back, "DL1ABC-10"), "... and back");
    check(subaudio_golay(0x001) == 0x0018EB && subaudio_golay(0x800) == 0x800C75 && subaudio_golay(0xABC) == 0xABC23C,
          "the Golay words of the document");
    int differ = 0;
    for (unsigned w = 0; w < 4096; w++) differ += subaudio_golay(w) != rx_code[w];
    check(differ == 0, "the code is the receiver's, word for word");
    check(!strcmp(symbols(&FULL), "03031330112330120202330020301101132023232210223122201032313121112131123232232103111100322011030112132132010122012312000102302202000323210122130203001100023302332311023010232123"),
          "the document's frame: OR7F, SvxLink, TG 26, a report, ON6URE");
    check(!strcmp(symbols(&BARE), "03031330112330120202333320132320131221010103101320021133111312030230222133131302012103201131113122310013"),
          "the document's frame: OR7F, idle");
    check(!strcmp(symbols(&DMR), "03031330112330120202320320321033003311123303133023101213213022211122022030330222120210230223331032210010320133223012321200332202"),
          "the document's frame: ON6URE/P, DMR, TG 2062");

    /* The flags: the frame of the document for them (docs/SUBAUDIO.md). */
    subaudio_info_t flagged = { .call = "ON0TST", .mode = SUBAUDIO_SVXLINK, .has_tg = true, .tg = 8670,
                                .flags = SUBAUDIO_F_CLIP | SUBAUDIO_F_REPEATER };
    subaudio_wire_t fw;
    subaudio_wire(&flagged, &fw);
    uint8_t d[SUBAUDIO_SYMS_MAX];
    int nd = subaudio_frame(&fw, d);
    snprintf(what, sizeof what, "ON0TST, SvxLink, TG 8670, clipping, a repeater: %d symbols, %s", nd, symbols(&flagged));
    check(nd == 128 && !strcmp(symbols(&flagged), "03031330112330120202330301303112022303112203122322000303233022311322002020131022122201330133213333320000303120022331232111103111"), what);

    puts("subaudio: the signal, through the receiver");
    const subaudio_info_t *all[] = { &FULL, &BARE, &DMR, &flagged };
    for (int k = 0; k < 4; k++)
        for (int l = 0; l < 2; l++) {
            float level = l ? -20.0f : -45.0f;
            subaudio_info_t in = *all[k];
            in.flags = (uint8_t)((k * 5 + l * 3) & 0xF);
            long n = frames_of(&in, level, 16, air);
            heard_t h[8];
            int got = receive(air, n, h, 8);
            bool ok = got >= 2;
            for (int i = 0; i < got; i++) ok = ok && same(&h[i], &in) && h[i].mended == 0;
            char f[5];
            flagtext(in.flags, f);
            snprintf(what, sizeof what, "%s, flags %s, at %.0f dB: %d frames in 16 s, every one as it was sent",
                     in.call, f, (double)level, got);
            check(ok, what);
        }
    long n = frames_of(&FULL, -30.0f, 16, air);
    heard_t h[8];
    int got = receive(air, n, h, 8);
    snprintf(what, sizeof what, "the first frame 300 ms in, the next one a second after it ends (%.2f s, %.2f s)",
             got > 0 ? (double)h[0].at / RATE : -1.0, got > 1 ? (double)h[1].at / RATE : -1.0);
    /* the middle of the sync word's first pulse: 0.3 s, 4 symbols of run-in, 6 of
     * the pulse; the next one after 175 symbols, the 12 of the last pulse and 1 s */
    check(got >= 2 && fabs((double)h[0].at / RATE - 0.620) < 0.02 &&
          fabs((double)(h[1].at - h[0].at) / RATE - ((175 + 12) * 0.032 + 1.0)) < 0.02, what);
    int most = 0;
    for (long i = 0; i < n; i++) if (abs(air[i]) > most) most = abs(air[i]);
    double peak = subaudio_peak(RATE, -30.0f) * 32768.0;
    snprintf(what, sizeof what, "never over the peak that is left free for it: %d, %.0f", most, peak);
    check(most <= peak + 1 && most > peak * 0.6, what);
    double in_band = band_db(air + RATE, 8 * RATE, 262, 298), below = band_db(air + RATE, 8 * RATE, 60, 255),
           above = band_db(air + RATE, 8 * RATE, 305, 3000);
    snprintf(what, sizeof what, "where: %.1f dBFS in 262..298 Hz, %.1f dB less on the CTCSS tones, %.1f dB less in the voice",
             in_band, in_band - below, in_band - above);
    check(in_band > -33 && in_band < -29 && in_band - below > 40 && in_band - above > 40, what);

    puts("subaudio: the voice, kept out of where the data is");
    subaudio_clear_t c;
    double gain[3];
    const double hz[3] = { 280, 343, 1000 };
    for (int k = 0; k < 3; k++) {
        subaudio_clear_init(&c, RATE);
        for (long i = 0; i < 2 * RATE; i++) air[i] = (int16_t)lrint(10000 * sin(2 * M_PI * hz[k] * i / RATE));
        subaudio_clear_run(&c, air, 2 * RATE, 1);
        int top = 0;
        for (long i = RATE; i < 2 * RATE; i++) if (abs(air[i]) > top) top = abs(air[i]);
        gain[k] = 20 * log10(top / 10000.0 + 1e-9);
    }
    snprintf(what, sizeof what, "%.1f dB at 280 Hz, %.1f dB at 343 Hz, %.2f dB at 1 kHz", gain[0], gain[1], gain[2]);
    check(gain[0] < -39 && gain[1] > -3.5 && gain[1] < -2.5 && fabs(gain[2]) < 0.3, what);

    puts("subaudio: a station's frame (docs/SUBAUDIO-INPUT.md)");
    static const subaudio_station_t SHORT = { .call = "ON6URE/P", .power_mw = 500 };
    static const subaudio_station_t SPOT = { .call = "OR7F-9", .power_mw = 25000, .has_radio = true,
                                             .type = SUBAUDIO_TYPE_SMARTSPOT, .fw_major = 24, .fw_minor = 11, .fw_patch = 3 };
    static const subaudio_station_t MORE = { .call = "DL1ABC", .has_radio = true, .type = 240, .fw_minor = 9,
                                             .more = 3, .extra = { 0xA5, 0x5A, 0x01 } };
    const subaudio_station_t *st[4] = { &PORTA, &SHORT, &SPOT, &MORE };
    static const char *const ST_SYMS[4] = {
        "03031330112330120202233120131032012211322221120120100113211130200323123330221021013100211323331233200101233033202323221101122003",
        "03031330112330120202233320012003003202020032113032203232213232210231031311002320222233331111203000023212",
        "03031330112330120202233120131032120213113210021022202302033010013331003302300221223121200310313211232032322032011323332023201111",
        "03031330112330120202232320300122022122231200302222003313113201212132202010021220102031012130030131112120002200232322323202332231111311200303122213310000",
    };
    check(subaudio_power_pack(5000) == 0x72 && subaudio_power_pack(500) == 0x32 && subaudio_power_pack(25000) == 0x99 &&
          subaudio_power_pack(10) == 0x01 && subaudio_power_pack(2500) == 0x59 && subaudio_power_pack(0) == 0 &&
          subaudio_power_pack(100000) == 0xCA && subaudio_power_pack(9000000) == 0xFF &&
          subaudio_power_unpack(0x72) == 5000 && subaudio_power_unpack(0x85) == 5000 && subaudio_power_unpack(0xFF) == 630000 &&
          subaudio_power_unpack(subaudio_power_pack(12345)) == 12000 && subaudio_power_unpack(subaudio_power_pack(4)) == 10,
          "the power is m * 10^(e-2) W in one byte: 5 W, 0.5 W, 25 W, 10 mW, 2.5 W, 100 W, and the nearest of what is not");
    for (int k = 0; k < 4; k++) {
        subaudio_wire_t sw;
        char text[64];
        subaudio_station_wire(st[k], &sw);
        nd = subaudio_frame(&sw, d);
        char got_syms[SUBAUDIO_SYMS_MAX + 1];
        for (int i = 0; i < nd; i++) got_syms[i] = (char)('0' + d[i]);
        got_syms[nd] = '\0';
        subaudio_station_text(st[k], text, sizeof text);
        snprintf(what, sizeof what, "the document's frame: %s, %s (%d symbols)", st[k]->call, text, nd);
        check(!strcmp(got_syms, ST_SYMS[k]), what);
    }
    char text[64];
    subaudio_station_text(&PORTA, text, sizeof text);
    bool words_ok = !strcmp(text, "PortaRF, firmware 1.2.3, 5 W");
    subaudio_station_text(&SHORT, text, sizeof text);
    words_ok = words_ok && !strcmp(text, "0.5 W");
    subaudio_station_text(&MORE, text, sizeof text);
    words_ok = words_ok && !strcmp(text, "radio type 240, firmware 0.9.0");
    subaudio_station_t ferrite = { .call = "ON6URE", .power_mw = 5000, .has_radio = true,
                                   .type = SUBAUDIO_TYPE_RT950PRO_FERRITE, .fw_major = 0, .fw_minor = 9, .fw_patch = 8 };
    subaudio_station_text(&ferrite, text, sizeof text);
    words_ok = words_ok && !strcmp(text, "RT-950 Pro (Ferrite), firmware 0.9.8, 5 W");
    check(words_ok, "in words: \"PortaRF, firmware 1.2.3, 5 W\", \"0.5 W\", \"radio type 240, firmware 0.9.0\", "
                    "\"RT-950 Pro (Ferrite), firmware 0.9.8, 5 W\"");
    {
        char line[128];
        subaudio_station_t back2;
        int fr = 0;
        float lv = 0;
        subaudio_station_line(&ferrite, 3, -31.5f, line, sizeof line);
        bool ok = !strcmp(line, "tailchaser:station call=ON6URE mw=5000 type=3 fw=0.9.8 frames=3 level=-31.5") &&
                  subaudio_station_parse(line, &back2, &fr, &lv) && same_station(&back2, &ferrite) && fr == 3 &&
                  fabs(lv + 31.5) < 0.01;
        subaudio_station_line(&SHORT, 1, -40.0f, line, sizeof line);
        ok = ok && subaudio_station_parse(line, &back2, &fr, &lv) && same_station(&back2, &SHORT) && !back2.has_radio;
        ok = ok && !subaudio_station_parse("CTCSS:88.5", &back2, &fr, &lv) &&
             subaudio_station_parse("tailchaser:station call=on4\"x<y mw=99999999 type=999 fw=99.99.99 new=1 frames=-4 "
                                    "level=77", &back2, &fr, &lv) &&
             !strcmp(back2.call, "ON4?X?Y") && back2.power_mw == 630000 && back2.fw_major == 31 && back2.fw_patch == 63 &&
             fr == 1 && lv == 0.0f;
        check(ok, "the line of text for the link to a repeater, and back; what does not belong in it is brought to order");
    }

    puts("subaudio: a station's position (docs/SUBAUDIO-INPUT.md, kind 1)");
    {
        static const subaudio_station_t AT[3] = {
            { .call = "ON4XXX", .has_pos = true, .lat = 51.21944, .lon = 2.89722 },
            { .call = "ON6URE/P", .has_pos = true, .lat = -33.9249, .lon = 18.4241, .ambiguity = 2 },
            { .call = "OR7F-9", .has_pos = true, .lat = 40.7128, .lon = -74.006 },
        };
        static const char *const AT_SYMS[3] = {
            "03031330112330120202230320333000013020313201312222013333103300133222003310102301000212200131332121031322001110310102003102223221320123033331202330012202",
            "03031330112330120202230320333000000020312310312232113031010131130113231302013200120212212303201120000133120110000032202113331311320230333232202222110011",
            "03031330112330120202230320333000122220121211012321013130021211312330030320003221223023312313101333101232113130312301022211333211211213111223130133123132",
        };
        check(subaudio_degrees_pack(51.21944, 90.0) == 0x48D86E && subaudio_degrees_pack(2.89722, 180.0) == 0x020F6C &&
              subaudio_degrees_pack(-33.9249, 90.0) == (int32_t)0xCFC052 - 0x1000000 &&
              subaudio_degrees_pack(90.0, 90.0) == 8388607 && subaudio_degrees_pack(-90.0, 90.0) == -8388608 &&
              subaudio_degrees_pack(180.0, 180.0) == 8388607 && subaudio_degrees_pack(-999.0, 180.0) == -8388608 &&
              fabs(subaudio_degrees_unpack(0x48D86E, 90.0) - 51.21944) < 6e-6 &&
              fabs(subaudio_degrees_unpack(subaudio_degrees_pack(-74.006, 180.0), 180.0) + 74.006) < 1.1e-5,
              "degrees as 24 bits: a latitude in steps of 90 / 2^23, a longitude of 180 / 2^23; the ends are held");
        for (int k = 0; k < 3; k++) {
            subaudio_wire_t sw;
            char where[48], got_syms[SUBAUDIO_SYMS_MAX + 1];
            subaudio_position_wire(&AT[k], &sw);
            nd = subaudio_frame(&sw, d);
            for (int i = 0; i < nd; i++) got_syms[i] = (char)('0' + d[i]);
            got_syms[nd] = '\0';
            subaudio_position_text(&AT[k], where, sizeof where);
            snprintf(what, sizeof what, "the document's frame: %.9s at %.40s (%d symbols)", AT[k].call, where, nd);
            check(nd == 152 && !strcmp(got_syms, AT_SYMS[k]), what);
        }
        /* who, where, who, where: by both receivers */
        subaudio_station_t both = PORTA;
        both.has_pos = true; both.lat = 51.21944; both.lon = 2.89722;
        air_t a = { .level_db = -30, .data = true, .where = true };
        static subaudio_heard_t sh[8];
        subaudio_station_wire(&both, &a.wire);
        subaudio_position_wire(&both, &a.wire2);
        make_air(&a, air, 24L * RATE);
        static long when[8];
        int mine = listen_to(air, 24L * RATE, sh, when, 8), theirs = receive(air, 24L * RATE, h, 8);
        bool ok = mine == 4 && theirs == 4;
        for (int i = 0; ok && i < 4; i++) {
            ok = sh[i].station && sh[i].kind == (i & 1) && h[i].station && h[i].kind == (i & 1) &&
                 !strcmp(sh[i].st.call, "ON4XXX") && !strcmp(h[i].call, "ON4XXX") && sh[i].mended == 0;
            if (i & 1)
                ok = ok && sh[i].st.has_pos && !sh[i].st.has_radio && fabs(sh[i].st.lat - 51.21944) < 6e-6 &&
                     fabs(sh[i].st.lon - 2.89722) < 1.1e-5 && fabs(h[i].lat - sh[i].st.lat) < 1e-9 &&
                     fabs(h[i].lon - sh[i].st.lon) < 1e-9;
            else
                ok = ok && same_station(&sh[i].st, &PORTA) && !sh[i].st.has_pos;
        }
        snprintf(what, sizeof what, "who, where, who, where in 24 s, by both receivers; the first position is in at "
                 "%.2f s of the transmission", mine >= 2 ? (double)when[1] / RATE : 0.0);
        check(ok && mine >= 2 && when[1] > 10 * RATE && when[1] < 12 * RATE, what);
        subaudio_station_t null = { .call = "ON4XXX", .has_pos = true };
        air_t z = { .level_db = -30, .data = true };
        subaudio_position_wire(&null, &z.wire);
        make_air(&z, air, 12L * RATE);
        check(listen_to(air, 12L * RATE, sh, NULL, 8) == 0 && receive(air, 12L * RATE, h, 8) == 0,
              "0 N 0 E is a receiver without a fix: such a frame is not taken");
        char line[160], worst[160];
        subaudio_station_t back2, far = { .call = "ON4XXXXXX", .power_mw = 630000, .has_radio = true, .type = 255,
                                          .fw_major = 31, .fw_minor = 31, .fw_patch = 63, .has_pos = true,
                                          .lat = -89.99999, .lon = -179.99999, .ambiguity = 4 };
        int fr = 0;
        float lv = 0;
        subaudio_station_line(&both, 2, -30.0f, line, sizeof line);
        subaudio_station_line(&far, 100000, -120.0f, worst, sizeof worst);
        ok = !strcmp(line, "tailchaser:station call=ON4XXX mw=5000 type=1 fw=1.2.3 frames=2 level=-30.0 lat=51.21944 "
                           "lon=2.89722") &&
             subaudio_station_parse(line, &back2, &fr, &lv) && same_station(&back2, &PORTA) && back2.has_pos &&
             fabs(back2.lat - 51.21944) < 6e-6 && fabs(back2.lon - 2.89722) < 1.1e-5 && back2.ambiguity == 0 &&
             strlen(worst) < 128 && subaudio_station_parse(worst, &back2, &fr, &lv) && back2.has_pos &&
             back2.ambiguity == 4 && back2.lon < -179.9999 &&
             subaudio_station_parse("tailchaser:station call=ON4XXX lat=91 lon=2", &back2, &fr, &lv) && !back2.has_pos &&
             subaudio_station_parse("tailchaser:station call=ON4XXX lat=51.2", &back2, &fr, &lv) && !back2.has_pos &&
             subaudio_station_parse("tailchaser:station call=ON4XXX lat=nan lon=3", &back2, &fr, &lv) && !back2.has_pos;
        snprintf(what, sizeof what, "the position in the line of text for the link, and back; the longest line is %d "
                 "characters of 127; a position out of range is none", (int)strlen(worst));
        check(ok, what);
    }

    puts("subaudio: the program's own receiver (src/subaudio.c), and the one from the document");
    for (int k = 0; k < 4; k++)
        for (int l = 0; l < 2; l++) {
            float level = l ? -20.0f : -45.0f;
            air_t a = { .level_db = level, .data = true };
            static subaudio_heard_t sh[8];
            subaudio_station_wire(st[k], &a.wire);
            make_air(&a, air, 16L * RATE);
            int mine = listen_to(air, 16L * RATE, sh, NULL, 8), theirs = receive(air, 16L * RATE, h, 8);
            bool ok = mine >= 2 && theirs == mine;
            double lvl = 0;
            for (int i = 0; i < mine; i++) {
                ok = ok && sh[i].station && same_station(&sh[i].st, st[k]) && sh[i].mended == 0;
                lvl += sh[i].level_db / mine;
            }
            for (int i = 0; i < theirs; i++)
                ok = ok && h[i].station && !strcmp(h[i].call, st[k]->call) && h[i].power_mw == (int)st[k]->power_mw &&
                     h[i].has_radio == st[k]->has_radio && h[i].type == st[k]->type && h[i].fw[0] == st[k]->fw_major &&
                     h[i].fw[1] == st[k]->fw_minor && h[i].fw[2] == st[k]->fw_patch && h[i].more == st[k]->more &&
                     h[i].mended == 0;
            snprintf(what, sizeof what, "%s at %.0f dB: %d frames in 16 s by both, as sent; heard at %.1f dBFS",
                     st[k]->call, (double)level, mine, lvl);
            check(ok && fabs(lvl - level) < 1.0, what);
        }
    {
        static subaudio_heard_t sh[8];
        long len = frames_of(&FULL, -30.0f, 16, air);
        int mine = listen_to(air, len, sh, NULL, 8);
        bool ok = mine >= 2;
        for (int i = 0; i < mine; i++)
            ok = ok && !sh[i].station && !strcmp(sh[i].node.call, "OR7F") && sh[i].node.tg == 26 &&
                 sh[i].node.report == 0x09 && !strcmp(sh[i].node.remote, "ON6URE") && sh[i].node.mode == SUBAUDIO_SVXLINK;
        snprintf(what, sizeof what, "a node's frame is told from a station's: %d of them, OR7F, TG 26, ON6URE", mine);
        check(ok, what);
    }
    {
        /* as a node's receiver may give it: under a talker, next to the highest CTCSS tone 12 dB over the data,
         * noise 10 dB under the data in its own band, after a radio's 300 Hz high-pass */
        air_t a = { .level_db = -30, .voice_db = -16, .ctcss_hz = 254.1, .ctcss_db = -18,
                    .noise_db = -40 + 10 * log10(8000.0 / 39.0625), .speaker = true };
        int sent, wrong;
        rnd_state = 0x9E3779B97F4A7C15ull;
        int good = taken(&a, &PORTA, 110, &sent, &wrong, NULL);
        snprintf(what, sizeof what, "under a talker, a 254.1 Hz tone 12 dB over it, noise 10 dB under it, a 300 Hz "
                 "high-pass: %d of %d frames, %d wrong", good, sent, wrong);
        check(good >= sent - 2 && wrong == 0, what);
        air_t none = { .voice_db = -16, .raw_voice = true, .ctcss_hz = 254.1, .ctcss_db = -18, .noise_db = -45 };
        static subaudio_heard_t sh[4];
        make_air(&none, air, 20L * RATE);
        int ghosts = listen_to(air, 20L * RATE, sh, NULL, 4);
        snprintf(what, sizeof what, "a talker and a tone with no frame under them: %d frames", ghosts);
        check(ghosts == 0, what);
    }

    puts("subaudio: a station's frame does not pass the high-pass");
    {
        air_t a = { .level_db = -20, .voice_db = -16, .data = true };
        static subaudio_heard_t sh[8];
        subaudio_station_wire(&PORTA, &a.wire);
        make_air(&a, air, 16L * RATE);
        double before = band_db(air + RATE, 8 * RATE, 262, 298);
        int heard_before = listen_to(air, 16L * RATE, sh, NULL, 8);
        subaudio_clear_init(&c, RATE);
        subaudio_clear_reset(&c);
        subaudio_clear_run(&c, air, 16 * RATE, 1);
        double after = band_db(air + RATE, 8 * RATE, 262, 298);
        int mine = listen_to(air, 16L * RATE, sh, NULL, 8), theirs = receive(air, 16L * RATE, h, 8);
        snprintf(what, sizeof what, "%.1f dBFS in 262..298 Hz before it (%d frames), %.1f dBFS after it (%d frames)",
                 before, heard_before, after, mine + theirs);
        check(heard_before >= 2 && before - after > 38 && mine == 0 && theirs == 0, what);
    }

    printf("subaudio: %s\n", failed ? "FAILED" : "all passed");
    return failed ? 1 : 0;
}

static void usage(void)
{
    fprintf(stderr,
            "usage: subaudiotest selftest\n"
            "       subaudiotest decode FILE.wav     the frames in a recording, by the receiver from the documents\n"
            "       subaudiotest listen FILE.wav     the same, by the program's own receiver\n"
            "       subaudiotest band FILE.wav LO HI [FROM TO]\n"
            "       subaudiotest measure | bench\n"
            "       subaudiotest make OUT.wav [key=value ...]\n"
            "  a station's transmission as a node's receiver gives it (16 kHz), to feed to a node\n"
            "  ([audio] alsa_device = file:OUT.wav) or to `listen`:\n"
            "    call=ON4XXX   the callsign in the frame\n"
            "    mw=5000       the power in milliwatts (0: not said)\n"
            "    type=1        the radio's type: 1 PortaRF, 2 SmartSPOT, 3 RT-950 Pro on Ferrite, 240..255 experiments\n"
            "    fw=1.2.3      its firmware; without type and fw the short frame is made\n"
            "    lat=51.21944 lon=2.89722   where it is, in degrees (south and west negative): every second\n"
            "                  frame is then its position.  amb=2: what the operator took off, 0..4\n"
            "    data=0        no frame at all\n"
            "    level=-30     the RMS of the data, dBFS\n"
            "    secs=10       how long\n"
            "    voice=IN.wav  speech to put it under (16 kHz; repeated to fill); it passes the transmitter's\n"
            "                  high-pass first.  voicedb=-16: a made-up talker at that level instead\n"
            "    rawvoice=1    ...without that high-pass (a transmitter that does not follow the format)\n"
            "    ctcss=88.5    a CTCSS tone, ctcssdb=-20 its level in dBFS\n"
            "    noise=-45     white noise, dBFS over the whole band\n"
            "    speaker=1     a radio's 300 Hz high-pass over all of it (its speaker output)\n"
            "    seed=1        another noise\n");
}

static void station_line(double t, const subaudio_station_t *s, int mended, const char *more)
{
    char fw[12];
    if (s->has_pos && !s->has_radio && !s->power_mw) {
        printf("%.3f kind=position call=%s lat=%.5f lon=%.5f ambiguity=%u mended=%d%s\n", t, s->call, s->lat, s->lon,
               (unsigned)s->ambiguity, mended, more);
        return;
    }
    subaudio_station_fw(s, fw);
    printf("%.3f kind=station call=%s power_mw=%u type=%s%u fw=%s more=%u mended=%d%s\n", t, s->call,
           (unsigned)s->power_mw, s->has_radio ? "" : "-", (unsigned)s->type, fw[0] ? fw : "-", (unsigned)s->more,
           mended, more);
}

static void node_line(double t, const char *call, int mode, bool has_tg, unsigned tg, bool has_report, int report,
                      const char *remote, int flags, int mended, const char *more)
{
    char f[5];
    flagtext(flags, f);
    printf("%.3f call=%s mode=%d tg=%s%u report=%s%d remote=%s flags=%s mended=%d%s\n", t, call, mode,
           has_tg ? "" : "-", tg, has_report ? "" : "-", report, remote[0] ? remote : "-", f, mended, more);
}

static int make(int argc, char **argv)
{
    subaudio_station_t s = { .call = "ON4XXX" };
    air_t a = { .level_db = -30, .data = true, .ctcss_db = -20 };
    double secs = 10;
    int vn = 0, vrate = 0;
    int16_t *v = NULL;
    for (int i = 3; i < argc; i++) {
        const char *k = argv[i], *val = strchr(k, '=');
        size_t kl = val ? (size_t)(val - k) : 0;
        unsigned f0 = 0, f1 = 0, f2 = 0;
        if (!val) { usage(); return 2; }
        val++;
#define IS(name) (kl == strlen(name) && !strncmp(k, name, kl))
        if (IS("call")) snprintf(s.call, sizeof s.call, "%s", val);
        else if (IS("mw")) s.power_mw = (uint32_t)strtoul(val, NULL, 10);
        else if (IS("type")) { s.type = (uint8_t)atoi(val); s.has_radio = true; }
        else if (IS("fw") && sscanf(val, "%u.%u.%u", &f0, &f1, &f2) >= 1) {
            s.fw_major = (uint8_t)(f0 > 31 ? 31 : f0); s.fw_minor = (uint8_t)(f1 > 31 ? 31 : f1);
            s.fw_patch = (uint8_t)(f2 > 63 ? 63 : f2); s.has_radio = true;
        }
        else if (IS("lat")) { s.lat = atof(val); s.has_pos = true; }
        else if (IS("lon")) { s.lon = atof(val); s.has_pos = true; }
        else if (IS("amb")) s.ambiguity = (uint8_t)atoi(val);
        else if (IS("data")) a.data = atoi(val) != 0;
        else if (IS("level")) a.level_db = atof(val);
        else if (IS("secs")) secs = atof(val);
        else if (IS("voicedb")) a.voice_db = atof(val);
        else if (IS("rawvoice")) a.raw_voice = atoi(val) != 0;
        else if (IS("ctcss")) a.ctcss_hz = atof(val);
        else if (IS("ctcssdb")) a.ctcss_db = atof(val);
        else if (IS("noise")) a.noise_db = atof(val);
        else if (IS("speaker")) a.speaker = atoi(val) != 0;
        else if (IS("seed")) rnd_state ^= strtoull(val, NULL, 10) * 0x9E3779B97F4A7C15ull;
        else if (IS("voice")) {
            v = wav_load(val, &vn, &vrate);
            if (!v || vrate != RATE || vn < 1) { fprintf(stderr, "subaudiotest: %s: no 16 kHz WAV\n", val); return 1; }
            a.voice = v; a.voice_n = vn;
        }
        else { fprintf(stderr, "subaudiotest: what is %s?\n", k); usage(); return 2; }
#undef IS
    }
    if (secs < 0.1 || secs > 3600) { usage(); return 2; }
    long n = (long)(secs * RATE);
    int16_t *air = malloc(sizeof(int16_t) * (size_t)n);
    subaudio_station_wire(&s, &a.wire);
    if (s.has_pos) {
        a.where = true;
        subaudio_position_wire(&s, &a.wire2);
    }
    make_air(&a, air, n);
    int rc = wav_save(argv[2], air, (int)n, RATE);
    free(air);
    free(v);
    if (rc) fprintf(stderr, "subaudiotest: cannot write %s\n", argv[2]);
    return rc ? 1 : 0;
}

int main(int argc, char **argv)
{
    rx_init();
    if (argc >= 2 && !strcmp(argv[1], "selftest"))
        return selftest();
    if (argc >= 2 && !strcmp(argv[1], "measure"))
        return measure();
    if (argc >= 2 && !strcmp(argv[1], "bench"))
        return bench();
    if (argc >= 3 && !strcmp(argv[1], "make"))
        return make(argc, argv);
    if (argc >= 3 && (!strcmp(argv[1], "decode") || !strcmp(argv[1], "listen") || !strcmp(argv[1], "band"))) {
        int n = 0, rate = 0;
        int16_t *pcm = wav_load(argv[2], &n, &rate);
        if (!pcm || rate != RATE) {
            fprintf(stderr, "subaudiotest: %s: no 16 kHz WAV\n", argv[2]);
            return 1;
        }
        if (!strcmp(argv[1], "band")) {
            if (argc < 5) { usage(); return 2; }
            long from = argc >= 7 ? (long)(atof(argv[5]) * RATE) : 0, to = argc >= 7 ? (long)(atof(argv[6]) * RATE) : n;
            if (from < 0) from = 0;
            if (to > n) to = n;
            if (to - from < RATE / 2) { fprintf(stderr, "subaudiotest: less than half a second\n"); return 1; }
            printf("%.1f\n", band_db(pcm + from, to - from, atof(argv[3]), atof(argv[4])));
        } else if (!strcmp(argv[1], "listen")) {
            static subaudio_heard_t sh[512];
            static long at[512];
            int got = listen_to(pcm, n, sh, at, 512);
            for (int i = 0; i < got; i++) {
                char more[48];
                snprintf(more, sizeof more, " level=%.1f sync=%.2f", (double)sh[i].level_db, (double)sh[i].sync);
                if (sh[i].station)
                    station_line((double)at[i] / RATE, &sh[i].st, sh[i].mended, more);
                else
                    node_line((double)at[i] / RATE, sh[i].node.call, sh[i].node.mode, sh[i].node.has_tg,
                              (unsigned)sh[i].node.tg, sh[i].node.has_report, sh[i].node.report, sh[i].node.remote,
                              sh[i].node.flags, sh[i].mended, more);
            }
        } else {
            static heard_t h[512];
            int got = receive(pcm, n, h, 512);
            for (int i = 0; i < got; i++) {
                if (h[i].station) {
                    subaudio_station_t s = { .has_pos = h[i].kind == 1, .lat = h[i].lat, .lon = h[i].lon,
                                             .ambiguity = (uint8_t)h[i].ambiguity,
                                             .power_mw = (uint32_t)h[i].power_mw, .has_radio = h[i].has_radio,
                                             .type = (uint8_t)h[i].type, .fw_major = (uint8_t)h[i].fw[0],
                                             .fw_minor = (uint8_t)h[i].fw[1], .fw_patch = (uint8_t)h[i].fw[2],
                                             .more = (uint8_t)h[i].more };
                    snprintf(s.call, sizeof s.call, "%s", h[i].call);
                    station_line((double)h[i].at / RATE, &s, h[i].mended, "");
                } else {
                    node_line((double)h[i].at / RATE, h[i].call, h[i].mode, h[i].has_tg, (unsigned)h[i].tg,
                              h[i].has_report, h[i].report, h[i].remote, h[i].flags, h[i].mended, "");
                }
            }
        }
        free(pcm);
        return 0;
    }
    usage();
    return 2;
}
