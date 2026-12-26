/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — a short data frame under the voice: subaudio.h, docs/SUBAUDIO.md.
 * The transmitter of SmartSPOT (Guru-RF), brought over; the flags are new. */
#include "subaudio.h"

#include <math.h>
#include <stdio.h>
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

/* ---- a station's frame ---- */

static const uint32_t POWER_UNIT[4] = { 10, 100, 1000, 10000 };     /* milliwatts */

uint8_t subaudio_power_pack(uint32_t mw)
{
    if (!mw)
        return 0;
    for (int e = 0; e < 4; e++)                 /* the smallest unit that says it as it is */
        if (mw % POWER_UNIT[e] == 0 && mw / POWER_UNIT[e] <= 63)
            return (uint8_t)(e << 6 | mw / POWER_UNIT[e]);
    for (int e = 0; e < 4; e++) {               /* else the nearest */
        uint32_t m = (mw + POWER_UNIT[e] / 2) / POWER_UNIT[e];
        if (m <= 63)
            return (uint8_t)(e << 6 | (m ? m : 1));
    }
    return 3 << 6 | 63;
}

uint32_t subaudio_power_unpack(uint8_t b) { return (uint32_t)(b & 63) * POWER_UNIT[b >> 6]; }

const char *subaudio_type_name(unsigned type)
{
    switch (type) {
    case SUBAUDIO_TYPE_PORTARF:    return "PortaRF";
    case SUBAUDIO_TYPE_SMARTSPOT:  return "SmartSPOT";
    case SUBAUDIO_TYPE_RT950PRO_FERRITE: return "RT-950 Pro (Ferrite)";
    default:                       return NULL;
    }
}

void subaudio_station_fw(const subaudio_station_t *s, char out[12])
{
    out[0] = '\0';
    if (s->has_radio && (s->fw_major || s->fw_minor || s->fw_patch))
        snprintf(out, 12, "%u.%u.%u", (unsigned)(s->fw_major & 31), (unsigned)(s->fw_minor & 31),
                 (unsigned)(s->fw_patch & 63));
}

void subaudio_station_watts(const subaudio_station_t *s, char out[12])
{
    out[0] = '\0';
    if (!s->power_mw)
        return;
    if (s->power_mw % 1000 == 0)
        snprintf(out, 12, "%u", (unsigned)(s->power_mw / 1000));
    else
        snprintf(out, 12, "%u.%0*u", (unsigned)(s->power_mw / 1000), s->power_mw % 100 ? 2 : 1,
                 (unsigned)(s->power_mw % 100 ? s->power_mw % 1000 / 10 : s->power_mw % 1000 / 100));
}

void subaudio_station_text(const subaudio_station_t *s, char *out, int room)
{
    char fw[12], w[12], type[24] = "";
    const char *name = s->has_radio ? subaudio_type_name(s->type) : NULL;
    subaudio_station_fw(s, fw);
    subaudio_station_watts(s, w);
    if (name)
        snprintf(type, sizeof type, "%s", name);
    else if (s->has_radio && s->type)
        snprintf(type, sizeof type, "radio type %u", (unsigned)s->type);
    snprintf(out, (size_t)room, "%s%s%s%s%s%s%s", type, type[0] && fw[0] ? ", " : "", fw[0] ? "firmware " : "", fw,
             (type[0] || fw[0]) && w[0] ? ", " : "", w, w[0] ? " W" : "");
}

int subaudio_position_decimals(unsigned ambiguity)
{
    static const int DEC[SUBAUDIO_AMBIGUITY_MAX + 1] = { 5, 3, 2, 1, 0 };
    return DEC[ambiguity > SUBAUDIO_AMBIGUITY_MAX ? SUBAUDIO_AMBIGUITY_MAX : ambiguity];
}

int32_t subaudio_degrees_pack(double deg, double half)
{
    if (!(deg >= -half)) deg = -half;           /* also what is no number */
    if (deg > half) deg = half;
    long v = lrint(deg * 8388608.0 / half);
    return (int32_t)(v > 8388607 ? 8388607 : v < -8388608 ? -8388608 : v);
}

double subaudio_degrees_unpack(int32_t v, double half) { return (double)v * half / 8388608.0; }

void subaudio_position_text(const subaudio_station_t *s, char *out, int room)
{
    snprintf(out, (size_t)room, "%.5f %c, %.5f %c", fabs(s->lat), s->lat < 0 ? 'S' : 'N', fabs(s->lon),
             s->lon < 0 ? 'W' : 'E');
}

void subaudio_position_wire(const subaudio_station_t *in, subaudio_wire_t *out)
{
    memset(out, 0, sizeof *out);
    out->station = out->position = true;
    out->call = subaudio_call_pack(in->call);
    out->pos_lat = subaudio_degrees_pack(in->lat, 90.0);
    out->pos_lon = subaudio_degrees_pack(in->lon, 180.0);
    out->pos_more = in->ambiguity > SUBAUDIO_AMBIGUITY_MAX ? SUBAUDIO_AMBIGUITY_MAX : in->ambiguity;
}

void subaudio_station_line(const subaudio_station_t *s, int frames, float level_db, char *out, int room)
{
    char radio[40] = "", where[56] = "";
    if (s->has_radio)
        snprintf(radio, sizeof radio, " type=%u fw=%u.%u.%u", (unsigned)s->type, (unsigned)(s->fw_major & 31),
                 (unsigned)(s->fw_minor & 31), (unsigned)(s->fw_patch & 63));
    if (s->has_pos) {
        int n = snprintf(where, sizeof where, " lat=%.5f lon=%.5f", s->lat, s->lon);
        if (s->ambiguity && n > 0 && n < (int)sizeof where)
            snprintf(where + n, sizeof where - (size_t)n, " amb=%u", (unsigned)s->ambiguity);
    }
    snprintf(out, (size_t)room, SUBAUDIO_LINE "call=%s mw=%u%s frames=%d level=%.1f%s", s->call,
             (unsigned)s->power_mw, radio, frames, (double)level_db, where);
}

bool subaudio_station_parse(const char *line, subaudio_station_t *s, int *frames, float *level_db)
{
    const size_t head = sizeof SUBAUDIO_LINE - 1;
    if (strncmp(line, SUBAUDIO_LINE, head))
        return false;
    memset(s, 0, sizeof *s);
    *frames = 1;
    *level_db = -120.0f;
    char buf[160], *save = NULL;
    double lat = 0.0, lon = 0.0;
    int    got_pos = 0;
    snprintf(buf, sizeof buf, "%s", line + head);
    for (char *tok = strtok_r(buf, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
        unsigned a = 0, b = 0, c = 0;
        if (!strncmp(tok, "lat=", 4)) {
            lat = strtod(tok + 4, NULL);
            got_pos |= 1;
        } else if (!strncmp(tok, "lon=", 4)) {
            lon = strtod(tok + 4, NULL);
            got_pos |= 2;
        } else if (!strncmp(tok, "amb=", 4)) {
            unsigned long v = strtoul(tok + 4, NULL, 10);
            s->ambiguity = (uint8_t)(v > SUBAUDIO_AMBIGUITY_MAX ? SUBAUDIO_AMBIGUITY_MAX : v);
        } else if (!strncmp(tok, "call=", 5)) {
            subaudio_call_unpack(subaudio_call_pack(tok + 5), s->call);
        } else if (!strncmp(tok, "mw=", 3)) {
            s->power_mw = subaudio_power_unpack(subaudio_power_pack((uint32_t)strtoul(tok + 3, NULL, 10)));
        } else if (!strncmp(tok, "type=", 5)) {
            s->has_radio = true;
            s->type = (uint8_t)(strtoul(tok + 5, NULL, 10) & 0xFF);
        } else if (!strncmp(tok, "fw=", 3) && sscanf(tok + 3, "%u.%u.%u", &a, &b, &c) == 3) {
            s->fw_major = (uint8_t)(a > 31 ? 31 : a);
            s->fw_minor = (uint8_t)(b > 31 ? 31 : b);
            s->fw_patch = (uint8_t)(c > 63 ? 63 : c);
        } else if (!strncmp(tok, "frames=", 7)) {
            long n = strtol(tok + 7, NULL, 10);
            *frames = n < 1 ? 1 : n > 100000 ? 100000 : (int)n;
        } else if (!strncmp(tok, "level=", 6)) {
            double v = strtod(tok + 6, NULL);
            *level_db = (float)(v < -120.0 ? -120.0 : v > 0.0 ? 0.0 : v);
        }                               /* a word that came later: not for us */
    }
    if (!s->has_radio)
        s->fw_major = s->fw_minor = s->fw_patch = 0;
    /* through the frame's own numbers: in range, and no finer than a frame can say */
    if (got_pos == 3 && lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0 && (lat != 0.0 || lon != 0.0)) {
        s->has_pos = true;
        s->lat = subaudio_degrees_unpack(subaudio_degrees_pack(lat, 90.0), 90.0);
        s->lon = subaudio_degrees_unpack(subaudio_degrees_pack(lon, 180.0), 180.0);
    } else {
        s->ambiguity = 0;
    }
    return s->call[0] != '\0';
}

void subaudio_station_wire(const subaudio_station_t *in, subaudio_wire_t *out)
{
    memset(out, 0, sizeof *out);
    out->station = true;
    out->call = subaudio_call_pack(in->call);
    out->st_power = subaudio_power_pack(in->power_mw);
    out->st_radio = in->has_radio;
    out->st_type = in->has_radio ? in->type : 0;
    if (in->has_radio)
        out->st_fw = (uint16_t)((in->fw_major > 31 ? 31 : in->fw_major) << 11 |
                                (in->fw_minor > 31 ? 31 : in->fw_minor) << 6 | (in->fw_patch > 63 ? 63 : in->fw_patch));
    out->st_more = in->more >= 6 ? 6 : in->more >= 3 ? 3 : 0;
    memcpy(out->st_extra, in->extra, out->st_more);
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
    unsigned head;
    uint8_t  body[2 + 6 + 3 + 1 + 6 + 2 + 2];
    int      n = 2;
    n += put48(body + n, w->call);
    if (w->station && w->position) {
        /* where a station is: version 1, kind 1, ten words. Three bytes of latitude, three of longitude, one more. */
        head = (unsigned)SUBAUDIO_VERSION_1 << 10 | (unsigned)SUBAUDIO_KIND_POSITION << 7 | 2u << 5;
        body[n++] = (uint8_t)((uint32_t)w->pos_lat >> 16);
        body[n++] = (uint8_t)((uint32_t)w->pos_lat >> 8);
        body[n++] = (uint8_t)w->pos_lat;
        body[n++] = (uint8_t)((uint32_t)w->pos_lon >> 16);
        body[n++] = (uint8_t)((uint32_t)w->pos_lon >> 8);
        body[n++] = (uint8_t)w->pos_lon;
        body[n++] = w->pos_more;
    } else if (w->station) {
        /* a station about itself (docs/SUBAUDIO-INPUT.md): version 1, the kind, and how many words follow.
         * The body is whole words: 7, 10, 13 or 16 bytes and the CRC. */
        int more = w->st_more >= 6 ? 6 : w->st_more >= 3 ? 3 : 0, radio = w->st_radio || more;
        head = (unsigned)SUBAUDIO_VERSION_1 << 10 | (unsigned)SUBAUDIO_KIND_STATION << 7 |
               (unsigned)(radio + more / 3) << 5;
        body[n++] = w->st_power;
        if (radio) {
            body[n++] = w->st_type;
            body[n++] = (uint8_t)(w->st_fw >> 8);
            body[n++] = (uint8_t)w->st_fw;
        }
        for (int i = 0; i < more; i++) body[n++] = w->st_extra[i];
    } else {
        /* a node: version 0, the mode, what follows the callsign, and the four flags */
        head = (unsigned)SUBAUDIO_VERSION << 10 | (unsigned)(w->mode & 7) << 7 |
               (unsigned)w->has_tg << 6 | (unsigned)w->has_report << 5 | (unsigned)w->has_remote << 4 |
               (unsigned)(w->flags & 0xF);
        if (w->has_tg) {
            body[n++] = (uint8_t)(w->tg >> 16);
            body[n++] = (uint8_t)(w->tg >> 8);
            body[n++] = (uint8_t)w->tg;
        }
        if (w->has_report) body[n++] = w->report;
        if (w->has_remote) n += put48(body + n, w->remote);
    }
    body[0] = (uint8_t)(head >> 8);
    body[1] = (uint8_t)head;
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

/* ---- the receiver ----
 * In four steps, as docs/SUBAUDIO.md "Receiving it" has them:
 *   1. the audio times e^(-j 2 pi 280 t), summed three times over a sixteenth of a symbol (the three sums keep what
 *      lies a multiple of that rate away, the voice at 780 Hz for one, more than 80 dB out of the 39 Hz that are kept);
 *   2. the transmitter's pulse over those values, 16 to a symbol;
 *   3. each value times the conjugate of the one a symbol earlier: the turn;
 *   4. the 16 turns of the sync word, looked for at every value; where they fit best, the header's word and then the
 *      words it says follow. */
#define DEC_LOOKS   16                          /* values in a symbol */
#define DEC_TAPS    (SUBAUDIO_SPAN * DEC_LOOKS + 1)
#define DEC_ZRING   256                         /* at least DEC_TAPS, a power of two */
#define DEC_RING    4096                        /* at least a whole frame of values, a power of two */
#define DEC_CAND    8                           /* places where a sync word may have been, followed at once */
#define DEC_FIT     0.70f                       /* how well the 16 turns have to fit: 1 is a clean signal, 0.25 noise */
#define DEC_MIX     14                          /* the carrier's table, bits */

enum { CAND_FREE = 0, CAND_PEAK, CAND_HEAD, CAND_BODY };

struct subaudio_dec {
    int       rate, step;                       /* samples to a value */
    int       nmix, mixpos, phase;
    int32_t  *mc, *ms;                          /* the 280 Hz, 7 turns of it */
    uint64_t  si[3], sq[3];                     /* the three sums, and what they were a value ago */
    uint64_t  ci[3], cq[3];
    double    scale;
    float     h[DEC_TAPS];
    float     zr[DEC_ZRING], zi[DEC_ZRING];     /* the values before the pulse */
    float     yr[DEC_RING], yi[DEC_RING];       /* ... and after it */
    long      m;                                /* how many so far */
    float     sync_c[SUBAUDIO_SYNC_SYMS], sync_s[SUBAUDIO_SYNC_SYMS];   /* the sync word's turns, backwards */
    struct cand {
        int   state, words;
        long  first, at;                        /* the first value that fitted; the best: the last symbol of the sync */
        float fit, rr, ri;                      /* how well; what is left over of the carrier, to be turned back */
        unsigned head;
        int   mended;
    } c[DEC_CAND];
};

static uint32_t GOLAY[4096];
static uint8_t  PN[24 * (1 + SUBAUDIO_WORDS_MAX)];

static void dec_tables(void)
{
    if (GOLAY[1])
        return;
    for (unsigned w = 0; w < 4096; w++) GOLAY[w] = subaudio_golay(w);
    unsigned reg = 0x1FF;
    for (size_t i = 0; i < sizeof PN; i++) {
        PN[i] = reg & 1;
        reg = reg >> 1 | ((reg ^ reg >> 5) & 1) << 8;
    }
}

/* The word that 24 received bits stand for: the one that differs in three bits at most. -1: none. */
static int mend(uint32_t got, int *mended)
{
    unsigned as_sent = got >> 12;
    if (GOLAY[as_sent] == got)
        return (int)as_sent;
    for (unsigned w = 0; w < 4096; w++) {
        int d = __builtin_popcount(GOLAY[w] ^ got);
        if (d <= 3) {
            *mended += d;
            return (int)w;
        }
    }
    return -1;
}

subaudio_dec_t *subaudio_dec_new(int rate)
{
    /* a symbol is 4 * rate / 125 samples; that and a sixteenth of it have to come out whole, and so has 7 turns of
     * the carrier in rate / 40 samples */
    if (rate < 8000 || rate > 48000 || (4L * rate) % (125 * DEC_LOOKS) || rate % 40)
        return NULL;
    subaudio_dec_t *d = calloc(1, sizeof *d);
    if (!d)
        return NULL;
    dec_tables();
    d->rate = rate;
    d->step = (int)(4L * rate / 125 / DEC_LOOKS);
    d->nmix = rate / 40;
    d->mc = malloc((size_t)d->nmix * sizeof *d->mc);
    d->ms = malloc((size_t)d->nmix * sizeof *d->ms);
    if (!d->mc || !d->ms) {
        subaudio_dec_free(d);
        return NULL;
    }
    for (int i = 0; i < d->nmix; i++) {
        d->mc[i] = (int32_t)lrint((1 << DEC_MIX) * cos(TWO_PI * 7.0 * i / d->nmix));
        d->ms[i] = (int32_t)lrint(-(1 << DEC_MIX) * sin(TWO_PI * 7.0 * i / d->nmix));
    }
    d->scale = 1.0 / ((double)d->step * d->step * d->step * (1 << DEC_MIX));
    for (int i = 0; i < DEC_TAPS; i++)
        d->h[i] = (float)rrc((double)i / DEC_LOOKS - SUBAUDIO_SPAN / 2.0);
    /* 00 +45, 01 +135, 10 -45, 11 -135 degrees */
    static const double DEG[4] = { 45, 135, -45, -135 };
    for (int i = 0; i < SUBAUDIO_SYNC_SYMS; i++) {
        double a = DEG[SUBAUDIO_SYNC >> (2 * i) & 3] * TWO_PI / 360.0;     /* i = 0: the last one sent */
        d->sync_c[i] = (float)cos(a);
        d->sync_s[i] = (float)sin(a);
    }
    return d;
}

void subaudio_dec_free(subaudio_dec_t *d)
{
    if (!d)
        return;
    free(d->mc);
    free(d->ms);
    free(d);
}

void subaudio_dec_reset(subaudio_dec_t *d)
{
    memset(d->si, 0, sizeof d->si); memset(d->sq, 0, sizeof d->sq);
    memset(d->ci, 0, sizeof d->ci); memset(d->cq, 0, sizeof d->cq);
    memset(d->zr, 0, sizeof d->zr); memset(d->zi, 0, sizeof d->zi);
    memset(d->yr, 0, sizeof d->yr); memset(d->yi, 0, sizeof d->yi);
    memset(d->c, 0, sizeof d->c);
    d->m = 0;
    d->phase = d->mixpos = 0;
}

/* The turn from the symbol before to the one at value `at`. */
static inline void turn(const subaudio_dec_t *d, long at, float *re, float *im)
{
    long a = at & (DEC_RING - 1), b = (at - DEC_LOOKS) & (DEC_RING - 1);
    *re = d->yr[a] * d->yr[b] + d->yi[a] * d->yi[b];
    *im = d->yi[a] * d->yr[b] - d->yr[a] * d->yi[b];
}

/* How well the 16 turns that end at value m are the sync word's, 0..1; and what all of them are turned by. */
static float sync_fit(const subaudio_dec_t *d, long m, float *rr, float *ri)
{
    float sr = 0.0f, sim = 0.0f, all = 1e-9f;
    for (int i = 0; i < SUBAUDIO_SYNC_SYMS; i++) {
        float re, im;
        turn(d, m - (long)i * DEC_LOOKS, &re, &im);
        sr += re * d->sync_c[i] + im * d->sync_s[i];
        sim += im * d->sync_c[i] - re * d->sync_s[i];
        all += sqrtf(re * re + im * im);
    }
    float mag = sqrtf(sr * sr + sim * sim);
    *rr = mag > 0.0f ? sr / mag : 1.0f;        /* its conjugate turns a symbol back */
    *ri = mag > 0.0f ? -sim / mag : 0.0f;
    return mag / all;
}

/* Symbols `from` to `to` after the sync word, as bits with the scrambling taken off. */
static void dec_bits(const subaudio_dec_t *d, const struct cand *c, int from, int to, uint8_t *bit, double *level)
{
    for (int s = from; s < to; s++) {
        float re, im;
        long at = c->at + (long)(s + 1) * DEC_LOOKS;
        turn(d, at, &re, &im);
        float x = re * c->rr - im * c->ri, y = re * c->ri + im * c->rr;
        /* the quarter it is in: +45 is 00, +135 is 01, -135 is 11, -45 is 10 */
        int di = y >= 0.0f ? (x > 0.0f ? 0 : 1) : (x < 0.0f ? 3 : 2);
        bit[2 * s] = (uint8_t)(di >> 1) ^ PN[2 * s];
        bit[2 * s + 1] = (uint8_t)(di & 1) ^ PN[2 * s + 1];
        long a = at & (DEC_RING - 1);
        *level += sqrt((double)d->yr[a] * d->yr[a] + (double)d->yi[a] * d->yi[a]);
    }
}

static uint64_t get48(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) v = v << 8 | p[i];
    return v;
}

/* The header's word. false: no code word, or a frame this receiver does not know. */
static bool dec_head(const subaudio_dec_t *d, struct cand *c)
{
    uint8_t  bit[24];
    double   level = 0.0;
    uint32_t got = 0;
    dec_bits(d, c, 0, 12, bit, &level);
    for (int b = 0; b < 24; b++) got = got << 1 | bit[b];
    c->mended = 0;
    int head = mend(got, &c->mended);
    if (head < 0)
        return false;
    c->head = (unsigned)head;
    if (head >> 10 == SUBAUDIO_VERSION) {
        int bytes = 6 + 3 * (head >> 6 & 1) + (head >> 5 & 1) + 6 * (head >> 4 & 1) + 2;
        c->words = (bytes * 8 + 11) / 12;
    } else if (head >> 10 == SUBAUDIO_VERSION_1) {
        c->words = 6 + 2 * (head >> 5 & 3);         /* whatever its kind is */
    } else {
        return false;
    }
    return true;
}

static bool dec_body(const subaudio_dec_t *d, struct cand *c, subaudio_heard_t *out)
{
    uint8_t bit[24 * (1 + SUBAUDIO_WORDS_MAX)];
    uint8_t body[2 + 18 + 2] = { (uint8_t)(c->head >> 8), (uint8_t)c->head };
    double  level = 0.0;
    int     words = c->words, mended = c->mended;
    bool    v1 = c->head >> 10 == SUBAUDIO_VERSION_1;
    dec_bits(d, c, 12, 12 + 12 * words, bit, &level);
    for (int k = 0; k < words; k++) {
        uint32_t got = 0;
        for (int b = 0; b < 24; b++) got = got << 1 | bit[24 + b * words + k];
        int w = mend(got, &mended);
        if (w < 0)
            return false;
        for (int b = 0; b < 12; b++) {
            int to = 16 + 12 * k + b;
            if (to < (int)sizeof body * 8 && (w >> (11 - b) & 1))
                body[to / 8] |= (uint8_t)(0x80 >> to % 8);
        }
    }
    int bytes = v1 ? words * 3 / 2
                   : 6 + 3 * (int)(c->head >> 6 & 1) + (int)(c->head >> 5 & 1) + 6 * (int)(c->head >> 4 & 1) + 2;
    if (crc16(body, bytes) != (body[bytes] << 8 | body[bytes + 1]))
        return false;
    int kind = v1 ? (int)(c->head >> 7 & 7) : 0;
    if (v1 && kind != SUBAUDIO_KIND_STATION && !(kind == SUBAUDIO_KIND_POSITION && bytes - 2 == 13))
        return false;                               /* a kind that came later: a good frame, and not for us */

    memset(out, 0, sizeof *out);
    const uint8_t *p = body + 2;
    out->mended = mended;
    out->sync = c->fit;
    /* at the middle of a symbol the pulses of a signal of RMS 1 add up to DEC_LOOKS / sqrt(2) */
    out->level_db = (float)(20.0 * log10(level / (12 * words) * sqrt(2.0) / DEC_LOOKS / 32768.0 + 1e-12));
    if (v1 && kind == SUBAUDIO_KIND_POSITION) {
        subaudio_station_t *s = &out->st;
        int32_t lat = (int32_t)((uint32_t)p[6] << 16 | (uint32_t)p[7] << 8 | p[8]);
        int32_t lon = (int32_t)((uint32_t)p[9] << 16 | (uint32_t)p[10] << 8 | p[11]);
        if (lat & 0x800000) lat -= 0x1000000;
        if (lon & 0x800000) lon -= 0x1000000;
        if (!lat && !lon)
            return false;                           /* 0 N 0 E: a receiver without a fix; such a frame says nothing */
        out->station = true;
        out->kind = kind;
        subaudio_call_unpack(get48(p), s->call);
        s->has_pos = true;
        s->lat = subaudio_degrees_unpack(lat, 90.0);
        s->lon = subaudio_degrees_unpack(lon, 180.0);
        s->ambiguity = (uint8_t)((p[12] & 7) > SUBAUDIO_AMBIGUITY_MAX ? SUBAUDIO_AMBIGUITY_MAX : p[12] & 7);
    } else if (v1) {
        subaudio_station_t *s = &out->st;
        out->station = true;
        subaudio_call_unpack(get48(p), s->call);
        s->power_mw = subaudio_power_unpack(p[6]);
        if (bytes - 2 >= 10) {
            s->has_radio = true;
            s->type = p[7];
            s->fw_major = p[8] >> 3;
            s->fw_minor = (uint8_t)((p[8] & 7) << 2 | p[9] >> 6);
            s->fw_patch = p[9] & 63;
            s->more = (uint8_t)(bytes - 2 - 10);
            memcpy(s->extra, p + 10, s->more);
        }
    } else {
        subaudio_info_t *in = &out->node;
        in->mode = c->head >> 7 & 7;
        in->flags = c->head & 0xF;
        subaudio_call_unpack(get48(p), in->call);
        p += 6;
        if (c->head >> 6 & 1) {
            in->has_tg = true;
            in->tg = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
            p += 3;
        }
        if (c->head >> 5 & 1) {
            in->has_report = true;
            in->report = *p++;
        }
        if (c->head >> 4 & 1)
            subaudio_call_unpack(get48(p), in->remote);
    }
    return true;
}

/* One value more is in the ring: the sync word, and the frames that are being followed. */
static bool dec_value(subaudio_dec_t *d, subaudio_heard_t *out)
{
    long m = d->m - 1;
    if (m < (long)(SUBAUDIO_SYNC_SYMS + 1) * DEC_LOOKS)
        return false;
    float rr, ri, fit = sync_fit(d, m, &rr, &ri);
    if (fit >= DEC_FIT) {
        struct cand *c = NULL, *spare = NULL;
        for (int i = 0; i < DEC_CAND; i++) {
            if (d->c[i].state == CAND_PEAK) c = &d->c[i];
            else if (d->c[i].state == CAND_FREE && !spare) spare = &d->c[i];
        }
        if (!c && !spare) {
            /* all are taken (a voice between two frames can look like a sync word, and what follows it like a
             * header, one time in two): the one that fitted worst makes room for a better one */
            spare = &d->c[0];
            for (int i = 1; i < DEC_CAND; i++)
                if (d->c[i].fit < spare->fit) spare = &d->c[i];
            if (spare->fit >= fit) spare = NULL;
        }
        if (!c && spare) {
            c = spare;
            c->state = CAND_PEAK;
            c->first = m;
            c->fit = 0.0f;
        }
        if (c && fit > c->fit) {
            c->fit = fit;
            c->at = m;
            c->rr = rr;
            c->ri = ri;
        }
    }
    for (int i = 0; i < DEC_CAND; i++) {
        struct cand *c = &d->c[i];
        if (c->state == CAND_PEAK && m >= c->first + DEC_LOOKS - 1)
            c->state = CAND_HEAD;                   /* the best place within a symbol is known */
        if (c->state == CAND_HEAD && m >= c->at + 12L * DEC_LOOKS)
            c->state = dec_head(d, c) ? CAND_BODY : CAND_FREE;
        if (c->state == CAND_BODY && m >= c->at + (12L + 12L * c->words) * DEC_LOOKS) {
            c->state = CAND_FREE;
            if (dec_body(d, c, out)) {
                memset(d->c, 0, sizeof d->c);
                return true;
            }
        }
    }
    return false;
}

bool subaudio_dec_run(subaudio_dec_t *d, const int16_t *pcm, int n, subaudio_heard_t *out)
{
    bool got = false;
    for (int i = 0; i < n; i++) {
        uint64_t vi = (uint64_t)(int64_t)(pcm[i] * d->mc[d->mixpos]), vq = (uint64_t)(int64_t)(pcm[i] * d->ms[d->mixpos]);
        if (++d->mixpos == d->nmix) d->mixpos = 0;
        d->si[0] += vi; d->si[1] += d->si[0]; d->si[2] += d->si[1];
        d->sq[0] += vq; d->sq[1] += d->sq[0]; d->sq[2] += d->sq[1];
        if (++d->phase < d->step)
            continue;
        d->phase = 0;
        uint64_t a = d->si[2], b = d->sq[2];
        for (int k = 0; k < 3; k++) {
            uint64_t t = a - d->ci[k], u = b - d->cq[k];
            d->ci[k] = a; d->cq[k] = b;
            a = t; b = u;
        }
        long z = d->m & (DEC_ZRING - 1);
        d->zr[z] = (float)((double)(int64_t)a * d->scale);
        d->zi[z] = (float)((double)(int64_t)b * d->scale);
        float yr = 0.0f, yi = 0.0f;
        long from = d->m - (DEC_TAPS - 1);
        for (int j = 0; j < DEC_TAPS; j++) {
            long at = (from + j) & (DEC_ZRING - 1);
            yr += d->zr[at] * d->h[j];
            yi += d->zi[at] * d->h[j];
        }
        d->yr[d->m & (DEC_RING - 1)] = yr;
        d->yi[d->m & (DEC_RING - 1)] = yi;
        d->m++;
        if (!got && dec_value(d, out))
            got = true;
    }
    return got;
}
