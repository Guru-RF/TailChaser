/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — a short data frame under the voice: subaudio.h, docs/SUBAUDIO.md.
 * The transmitter of SmartSPOT (Guru-RF), brought over; the flags are new. */
#include "subaudio.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TWO_PI 6.283185307179586476925

/* ---- what a frame says, as bits ---- */

/* 0 is no character (the end of a short callsign), 39 is one that the alphabet does not have. */
static const char ALPHABET[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/-?";

uint64_t subaudio_call_pack(const char *call)
{
    uint64_t v = 0;
    size_t   len = call ? strlen(call) : 0;
    for (size_t i = 0; i < SUBAUDIO_CALL; i++) {
        char c = i < len ? call[i] : ' ';
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        const char *at = c ? strchr(ALPHABET, c) : NULL;
        v = v * 40 + (uint64_t)(at ? at - ALPHABET : 39);
    }
    return v;
}

void subaudio_call_unpack(uint64_t v, char out[SUBAUDIO_CALL + 1])
{
    for (int i = SUBAUDIO_CALL - 1; i >= 0; i--) {
        out[i] = ALPHABET[v % 40];
        v /= 40;
    }
    int n = SUBAUDIO_CALL;
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = '\0';
}

uint8_t subaudio_report(int s, int r)
{
    if (s < 0) s = 0;
    if (s > 15) s = 15;
    if (r < 0 || r > 5) r = 0;
    return (uint8_t)(r << 4 | s);
}

void subaudio_wire(const subaudio_info_t *in, subaudio_wire_t *out)
{
    memset(out, 0, sizeof *out);
    out->call = subaudio_call_pack(in->call);
    out->mode = in->mode & 7;
    out->has_tg = in->has_tg && in->tg < ((uint32_t)1 << 24);
    out->tg = out->has_tg ? in->tg : 0;
    out->has_report = in->has_report;
    out->report = in->has_report ? in->report : 0;
    out->has_remote = in->remote[0] != '\0';
    out->remote = out->has_remote ? subaudio_call_pack(in->remote) : 0;
    out->flags = in->flags & 0xF;
}

/* The check bits are what is left of the word, moved up by 11, when it is divided by x^11 + x^10 + x^6 + x^5 + x^4 +
 * x^2 + 1; the last bit makes the number of ones even. */
uint32_t subaudio_golay(unsigned word)
{
    uint32_t rest = (uint32_t)(word & 0xFFF) << 11;
    for (int i = 22; i >= 11; i--)
        if (rest >> i & 1)
            rest ^= (uint32_t)0xC75 << (i - 11);
    uint32_t code = (uint32_t)(word & 0xFFF) << 11 | rest, ones = 0;
    for (int i = 0; i < 23; i++) ones += code >> i & 1;
    return code << 1 | (ones & 1);
}

/* CRC-16/CCITT-FALSE: x^16 + x^12 + x^5 + 1, begun at 0xFFFF, the first bit of each byte first. */
static uint16_t crc16(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFF;
    for (int i = 0; i < n; i++) {
        c ^= (uint16_t)(p[i] << 8);
        for (int b = 0; b < 8; b++)
            c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1);
    }
    return c;
}

static int put48(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 6; i++) p[i] = (uint8_t)(v >> (40 - 8 * i));
    return 6;
}

int subaudio_frame(const subaudio_wire_t *w, uint8_t dibit[SUBAUDIO_SYMS_MAX])
{
    static const uint8_t RUNIN[SUBAUDIO_RUNIN] = { 0, 3, 0, 3 };
    /* the header: version, mode, what follows the callsign, and the four flags */
    unsigned head = (unsigned)SUBAUDIO_VERSION << 10 | (unsigned)(w->mode & 7) << 7 |
                    (unsigned)w->has_tg << 6 | (unsigned)w->has_report << 5 | (unsigned)w->has_remote << 4 |
                    (unsigned)(w->flags & 0xF);
    uint8_t  body[2 + 6 + 3 + 1 + 6 + 2 + 2] = { (uint8_t)(head >> 8), (uint8_t)head };
    int      n = 2;
    n += put48(body + n, w->call);
    if (w->has_tg) {
        body[n++] = (uint8_t)(w->tg >> 16);
        body[n++] = (uint8_t)(w->tg >> 8);
        body[n++] = (uint8_t)w->tg;
    }
    if (w->has_report) body[n++] = w->report;
    if (w->has_remote) n += put48(body + n, w->remote);
    uint16_t crc = crc16(body, n);
    body[n++] = (uint8_t)(crc >> 8);
    body[n++] = (uint8_t)crc;
    body[n] = body[n + 1] = 0;                  /* what fills the last word */

    /* the body without the two bytes of the header, which has a word of its own: twelve bits to a word */
    int      bits = (n - 2) * 8, words = (bits + 11) / 12;
    uint32_t code[SUBAUDIO_WORDS_MAX];
    for (int k = 0; k < words; k++) {
        unsigned v = 0;
        for (int b = 0; b < 12; b++) {
            int at = 16 + 12 * k + b;
            v = v << 1 | (body[at / 8] >> (7 - at % 8) & 1);
        }
        code[k] = subaudio_golay(v);
    }

    /* on the air: the header's word, then the first bit of every word of the body, the second of every word, ... */
    uint8_t  chan[24 * (1 + SUBAUDIO_WORDS_MAX)];
    int      m = 0;
    uint32_t h = subaudio_golay(head);
    for (int b = 23; b >= 0; b--) chan[m++] = h >> b & 1;
    for (int b = 23; b >= 0; b--)
        for (int k = 0; k < words; k++) chan[m++] = code[k] >> b & 1;

    /* ... each of them turned over, or not, by the next bit of a fixed sequence (x^9 + x^5 + 1, begun at all ones) */
    unsigned reg = 0x1FF;
    for (int i = 0; i < m; i++) {
        chan[i] ^= reg & 1;
        reg = reg >> 1 | ((reg ^ reg >> 5) & 1) << 8;
    }

    int s = 0;
    for (int i = 0; i < SUBAUDIO_RUNIN; i++) dibit[s++] = RUNIN[i];
    for (int i = SUBAUDIO_SYNC_SYMS - 1; i >= 0; i--) dibit[s++] = SUBAUDIO_SYNC >> (2 * i) & 3;
    for (int i = 0; i < m; i += 2) dibit[s++] = (uint8_t)(chan[i] << 1 | chan[i + 1]);
    return s;
}

/* ---- the frame as audio ---- */

/* The root raised cosine pulse, t in symbols. */
static double rrc(double t)
{
    const double a = SUBAUDIO_ROLLOFF, pi = TWO_PI / 2.0;
    if (fabs(t) < 1e-9)
        return 1.0 - a + 4.0 * a / pi;
    if (fabs(fabs(t) - 1.0 / (4.0 * a)) < 1e-9)
        return a / sqrt(2.0) * ((1.0 + 2.0 / pi) * sin(pi / (4.0 * a)) + (1.0 - 2.0 / pi) * cos(pi / (4.0 * a)));
    return (sin(pi * t * (1.0 - a)) + 4.0 * a * t * cos(pi * t * (1.0 + a))) / (pi * t * (1.0 - 16.0 * a * a * t * t));
}

bool subaudio_enc_init(subaudio_enc_t *e, int rate, float level_db)
{
    memset(e, 0, sizeof *e);
    /* 31.25 symbols a second: 4 * rate / 125 samples each, and that has to come out whole */
    if (rate < 8000 || rate > 48000 || (4L * rate) % 125)
        return false;
    e->rate = rate;
    e->sps = (int)(4L * rate / 125);
    int taps = SUBAUDIO_SPAN * e->sps + 1;
    e->pulse = malloc((size_t)taps * sizeof *e->pulse);
    if (!e->pulse)
        return false;
    for (int i = 0; i < taps; i++)
        e->pulse[i] = (float)rrc((double)i / e->sps - SUBAUDIO_SPAN / 2.0);
    /* the most the pulses of all symbols can add up to, whatever the symbols are */
    double most = 0.0;
    for (int p = 0; p < e->sps; p++) {
        double sum = 0.0;
        for (int i = p; i < taps; i += e->sps) sum += fabs(e->pulse[i]);
        if (sum > most) most = sum;
    }
    e->most = most;
    subaudio_enc_level(e, level_db);
    e->step = TWO_PI * SUBAUDIO_CARRIER_HZ / rate;
    subaudio_enc_off(e);
    return true;
}

void subaudio_enc_free(subaudio_enc_t *e)
{
    free(e->pulse);
    e->pulse = NULL;
}

void subaudio_enc_level(subaudio_enc_t *e, float level_db)
{
    e->amp = 32768.0 * pow(10.0, (double)level_db / 20.0) * sqrt(2.0);
    e->peak = e->amp * e->most;
}

double subaudio_peak(int rate, float level_db)
{
    subaudio_enc_t e;
    if (!subaudio_enc_init(&e, rate, level_db))
        return 0.0;
    double p = e.peak / 32768.0;
    subaudio_enc_free(&e);
    return p;
}

void subaudio_enc_off(subaudio_enc_t *e)
{
    e->nsym = 0;
    e->pos = 0;
    e->wait = (long)e->rate * SUBAUDIO_LEAD_MS / 1000;
}

static void begin(subaudio_enc_t *e, const subaudio_wire_t *now)
{
    uint8_t dibit[SUBAUDIO_SYMS_MAX];
    /* what a bit pair turns the carrier by, in eighths of a turn: 00 +1, 01 +3, 11 -3, 10 -1 */
    static const uint8_t TURN[4] = { 1, 3, 7, 5 };
    unsigned at = 0;
    e->nsym = subaudio_frame(now, dibit);
    for (int k = 0; k < e->nsym; k++) {
        at = (at + TURN[dibit[k]]) & 7;
        e->phase[k] = (uint8_t)at;
    }
    e->pos = 0;
    e->turn = 0.0;
    e->frames++;
}

int subaudio_enc_add(subaudio_enc_t *e, int16_t *pcm, int n, int stride, const subaudio_wire_t *now)
{
    static const double C8[8] = { 1, 0.70710678118654752, 0, -0.70710678118654752, -1, -0.70710678118654752, 0, 0.70710678118654752 };
    static const double S8[8] = { 0, 0.70710678118654752, 1, 0.70710678118654752, 0, -0.70710678118654752, -1, -0.70710678118654752 };
    int cut = 0;
    if (!e->pulse)
        return 0;
    const long span = (long)SUBAUDIO_SPAN * e->sps;
    for (int i = 0; i < n; i++) {
        if (!e->nsym) {
            if (e->wait > 0) { e->wait--; continue; }
            if (!now) continue;
            begin(e, now);
        }
        /* the symbols whose pulse reaches this sample: symbol k has its own from k * sps on, for `span` samples */
        long first = e->pos > span ? (e->pos - span + e->sps - 1) / e->sps : 0, last = e->pos / e->sps;
        if (last > e->nsym - 1) last = e->nsym - 1;
        double re = 0.0, im = 0.0;
        for (long k = first; k <= last; k++) {
            double h = e->pulse[e->pos - k * e->sps];
            re += h * C8[e->phase[k]];
            im += h * S8[e->phase[k]];
        }
        long v = pcm[(size_t)i * (size_t)stride] + lrint(e->amp * (re * cos(e->turn) - im * sin(e->turn)));
        e->turn += e->step;
        if (e->turn >= TWO_PI) e->turn -= TWO_PI;
        if (v > 32767 || v < -32768) cut++;
        pcm[(size_t)i * (size_t)stride] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        if (++e->pos > (long)(e->nsym - 1) * e->sps + span) {  /* the last symbol's pulse is over */
            e->nsym = 0;
            e->wait = (long)e->rate * SUBAUDIO_GAP_MS / 1000;
        }
    }
    return cut;
}

/* ---- the voice, kept out of where the data is ----
 * The inverse Chebyshev high-pass in the s plane, for a stop band that ends at 1: zeros at j cos(theta), poles at
 * -sinh(a) sin(theta) + j cosh(a) cos(theta), theta = (2k - 1) pi / 2n, a = asinh(sqrt(10^(dB/10) - 1)) / n. Each
 * pair, moved to where the stop band ends here (the tangent, the prewarped edge), goes through the bilinear
 * transform. */
#define CLEAR_EDGE_HZ 300.0
#define CLEAR_DB      40.0

void subaudio_clear_init(subaudio_clear_t *c, int rate)
{
    const int    n = 2 * SUBAUDIO_CLEAR_SECTIONS;
    const double a = asinh(sqrt(pow(10.0, CLEAR_DB / 10.0) - 1.0)) / n;
    const double edge = tan(TWO_PI / 2.0 * CLEAR_EDGE_HZ / rate);
    for (int k = 0; k < SUBAUDIO_CLEAR_SECTIONS; k++) {
        double th = (2 * k + 1) * TWO_PI / (4.0 * n);
        double sg = edge * sinh(a) * sin(th), om = edge * cosh(a) * cos(th);
        double p = sg * sg + om * om, z = edge * cos(th) * edge * cos(th), norm = 1.0 / (1.0 + 2.0 * sg + p);
        c->sec[k] = (subaudio_sec_t){
            .b0 = (1.0 + z) * norm, .b1 = 2.0 * (z - 1.0) * norm,
            .a1 = 2.0 * (p - 1.0) * norm, .a2 = (1.0 - 2.0 * sg + p) * norm,
        };
    }
}

void subaudio_clear_reset(subaudio_clear_t *c)
{
    for (int k = 0; k < SUBAUDIO_CLEAR_SECTIONS; k++)
        c->sec[k].z1 = c->sec[k].z2 = 0.0;
}

void subaudio_clear_run(subaudio_clear_t *c, int16_t *pcm, int n, int stride)
{
    for (int i = 0; i < n; i++, pcm += stride) {
        double x = *pcm;
        for (int k = 0; k < SUBAUDIO_CLEAR_SECTIONS; k++) {
            subaudio_sec_t *q = &c->sec[k];
            double y = q->b0 * x + q->z1;
            q->z1 = q->b1 * x - q->a1 * y + q->z2;
            q->z2 = q->b0 * x - q->a2 * y;
            x = y;
        }
        *pcm = (int16_t)(x > 32767.0 ? 32767 : x < -32768.0 ? -32768 : lrint(x));
    }
}
