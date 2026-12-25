/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* subaudiotest — the data frame under the voice by itself (docs/SUBAUDIO.md).
 *
 *   subaudiotest selftest          the format against the document's frames,
 *                                  and the modulator against the receiver below
 *   subaudiotest decode FILE.wav   every frame in a recording (16 kHz, the
 *                                  first channel), one line each
 *
 * The receiver is written from the document (it is SmartSPOT's test receiver,
 * brought over); the program itself has none. */
#include <complex.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    if (head < 0 || head >> 10 != 0) return false;
    h->mode = head >> 7 & 7;
    h->has_tg = head >> 6 & 1; h->has_report = head >> 5 & 1; h->has_remote = head >> 4 & 1;
    h->flags = head & 0xF;
    int bytes = 6 + 3 * h->has_tg + h->has_report + 6 * h->has_remote + 2, words = (bytes * 8 + 11) / 12;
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

static int selftest(void)
{
    static int16_t air[RATE * 20];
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

    printf("subaudio: %s\n", failed ? "FAILED" : "all passed");
    return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
    rx_init();
    if (argc >= 2 && !strcmp(argv[1], "selftest"))
        return selftest();
    if (argc >= 3 && !strcmp(argv[1], "decode")) {
        int n = 0, rate = 0;
        int16_t *pcm = wav_load(argv[2], &n, &rate);
        if (!pcm || rate != RATE) {
            fprintf(stderr, "subaudiotest: %s: no 16 kHz WAV\n", argv[2]);
            return 1;
        }
        static heard_t h[512];
        int got = receive(pcm, n, h, 512);
        for (int i = 0; i < got; i++) {
            char f[5];
            flagtext(h[i].flags, f);
            printf("%.3f call=%s mode=%d tg=%s%u report=%s%d remote=%s flags=%s mended=%d\n",
                   (double)h[i].at / RATE, h[i].call, h[i].mode, h[i].has_tg ? "" : "-", (unsigned)h[i].tg,
                   h[i].has_report ? "" : "-", h[i].report, h[i].remote[0] ? h[i].remote : "-", f, h[i].mended);
        }
        free(pcm);
        return 0;
    }
    fprintf(stderr, "usage: subaudiotest selftest\n       subaudiotest decode FILE.wav\n");
    return 2;
}
