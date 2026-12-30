/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
#include "audioproc.h"

#include <math.h>
#include <string.h>

#define PI_F 3.14159265358979f

/* ------------------------------------------------------------------ */
/* the normaliser                                                      */

#define AGC_FLOOR_DB     -65.0f     /* quieter than this is not a talker           */
#define AGC_WINDOW_DB     18.0f     /* frames this far under the level are pauses  */
#define AGC_ATTACK        0.35f     /* level follows louder frames: ~50 ms         */
#define AGC_RELEASE       0.02f     /* ... and quieter ones: ~1 s                  */
#define AGC_DOWN_DB        3.0f     /* gain steps per 20 ms frame: down fast,      */
#define AGC_UP_DB          0.12f    /*   up slowly (6 dB/s) — no pumping           */
#define AGC_PAUSE_DB       6.0f    /* this far under the speech level: a pause,    */
#define AGC_HOLD_MS       1500      /*   until it has lasted this long              */
#define AGC_KNEE           0.70f    /* soft clip above this share of the ceiling: 3 dB under it */

void agc_default_params(agc_params_t *p)
{
    memset(p, 0, sizeof *p);
    p->enabled     = true;
    p->sample_rate = 16000;
    p->target_db   = -20.0f;
    p->max_gain_db = 30.0f;
    p->min_gain_db = -20.0f;
    p->peak_db     = -1.0f;
}

void agc_init(agc_t *a, const agc_params_t *p)
{
    memset(a, 0, sizeof *a);
    a->p = *p;
    a->applied = 1.0f;
    float pk = a->p.peak_db > 0.0f ? 0.0f : a->p.peak_db < -12.0f ? -12.0f : a->p.peak_db;
    a->ceil = powf(10.0f, pk / 20.0f);
    a->knee = AGC_KNEE * a->ceil;
}

void agc_begin_over(agc_t *a)
{
    a->have_level = false;
    a->quiet_ms = 0;
    a->sum_in_db = a->sum_gain_db = 0.0;
    a->measured = 0;
}

bool agc_over_stats(const agc_t *a, float *in_db, float *gain_db)
{
    if (a->measured == 0)
        return false;
    *in_db   = (float)(a->sum_in_db / a->measured);
    *gain_db = (float)(a->sum_gain_db / a->measured);
    return true;
}

void deemph_init(deemph_t *d, int sample_rate)
{
    d->a = 1.0f - expf(-2.0f * PI_F * 300.0f / (float)sample_rate);
    d->gain = sqrtf(1.0f + (1000.0f / 300.0f) * (1000.0f / 300.0f));
    d->y = 0.0f;
}

void deemph_process(deemph_t *d, int16_t *pcm, int n)
{
    float y = d->y;
    for (int i = 0; i < n; i++) {
        y += d->a * ((float)pcm[i] - y);
        float v = y * d->gain;
        pcm[i] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : lrintf(v));
    }
    d->y = y;
}

/* ---- the voice band ---- */

static void band_sec(band_sec_t *q, double fs, double f0, double Q, bool high)
{
    double w = 2.0 * 3.14159265358979 * f0 / fs, cw = cos(w), al = sin(w) / (2.0 * Q), a0 = 1.0 + al;
    double k = high ? (1.0 + cw) / 2.0 : (1.0 - cw) / 2.0;
    q->b0 = (float)(k / a0);
    q->b1 = (float)((high ? -2.0 * k : 2.0 * k) / a0);
    q->b2 = (float)(k / a0);
    q->a1 = (float)(-2.0 * cw / a0);
    q->a2 = (float)((1.0 - al) / a0);
    q->z1 = q->z2 = 0.0f;
}

void band_init(band_t *b, int sample_rate, bool highpass, bool lowpass)
{
    memset(b, 0, sizeof *b);
    static const double Q[2] = { 0.5412, 1.3066 };      /* two sections: 4th-order Butterworth */
    for (int i = 0; i < 2; i++) {
        if (highpass) band_sec(&b->sec[b->n++], sample_rate, 300.0, Q[i], true);
        if (lowpass)  band_sec(&b->sec[b->n++], sample_rate, 3000.0, Q[i], false);
    }
}

void band_reset(band_t *b)
{
    for (int i = 0; i < b->n; i++)
        b->sec[i].z1 = b->sec[i].z2 = 0.0f;
}

void band_process(band_t *b, int16_t *pcm, int n)
{
    if (b->n == 0)
        return;
    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i];
        for (int k = 0; k < b->n; k++) {        /* transposed direct form II */
            band_sec_t *q = &b->sec[k];
            float y = q->b0 * x + q->z1;
            q->z1 = q->b1 * x - q->a1 * y + q->z2;
            q->z2 = q->b2 * x - q->a2 * y;
            x = y;
        }
        pcm[i] = (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : lrintf(x));
    }
}

void noisemeter_init(noisemeter_t *m, int sample_rate, int above_hz)
{
    memset(m, 0, sizeof *m);
    /* 4th-order Butterworth high-pass, at 5.5 kHz for a radio's own audio */
    static const double Q[2] = { 0.54119610, 1.30656296 };
    double w = 2.0 * 3.14159265358979 * (double)above_hz / sample_rate, cs = cos(w);
    for (int s = 0; s < 2; s++) {
        double al = sin(w) / (2.0 * Q[s]), a0 = 1.0 + al;
        m->b0[s] = m->b2[s] = (float)((1.0 + cs) / 2.0 / a0);
        m->b1[s] = (float)(-(1.0 + cs) / a0);
        m->a1[s] = (float)(-2.0 * cs / a0);
        m->a2[s] = (float)((1.0 - al) / a0);
    }
    m->db = -120.0f;
}

float noisemeter_process(noisemeter_t *m, const int16_t *pcm, int n)
{
    double acc = 0.0;
    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i] / 32768.0f;
        for (int s = 0; s < 2; s++) {
            float y = m->b0[s] * x + m->z1[s];
            m->z1[s] = m->b1[s] * x - m->a1[s] * y + m->z2[s];
            m->z2[s] = m->b2[s] * x - m->a2[s] * y;
            x = y;
        }
        acc += (double)x * x;
    }
    float db = 10.0f * log10f((float)(acc / (n > 0 ? n : 1)) + 1e-12f);
    if (!m->have) { m->db = db; m->have = true; }
    else          m->db += (db - m->db) * 0.15f;        /* about 130 ms at 20 ms frames */
    return m->db;
}

float noisemeter_siglev(float db, float open_db, float full_db)
{
    float v = 100.0f * (open_db - db) / (open_db - full_db);
    return v < 0.0f ? 0.0f : v > 100.0f ? 100.0f : v;
}

void lvl_reset(lvl_t *l) { memset(l, 0, sizeof *l); }

void lvl_add(lvl_t *l, const int16_t *pcm, int n)
{
    if (n <= 0)
        return;
    double acc = 0.0;
    for (int i = 0; i < n; i++) {
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (v > l->peak) l->peak = v;
        acc += (double)pcm[i] * pcm[i];
    }
    acc /= (double)n * 32768.0 * 32768.0;
    if (acc > 1e-5) {                   /* -50 dBFS */
        l->sum += acc;
        l->frames++;
    }
}

float lvl_db(const lvl_t *l)
{
    return l->frames > 0 ? 10.0f * log10f((float)(l->sum / l->frames)) : -120.0f;
}

float lvl_peak_db(const lvl_t *l)
{
    return l->peak > 0 ? 20.0f * log10f((float)l->peak / 32768.0f) : -120.0f;
}

/* Everything above the knee is bent towards the ceiling, never over it. The
 * ceiling is under full scale ([audio] normalize_peak_db, -1): the voice codec
 * on the way to the talkgroup puts back a little of a peak, and a peak sent at
 * full scale would come out clipped at the other end. */
static inline float soft_clip(float v, float knee, float ceil)
{
    float m = fabsf(v);
    if (m <= knee)
        return v;
    float y = knee + (ceil - knee) * tanhf((m - knee) / (ceil - knee));
    return v < 0 ? -y : y;
}

void agc_process(agc_t *a, int16_t *pcm, int n)
{
    agc_measure(a, pcm, n);
    agc_apply(a, pcm, n);
}

void agc_measure(agc_t *a, const int16_t *pcm, int n)
{
    if (!a->p.enabled || n <= 0)
        return;

    /* ---- how loud is this frame (above ~200 Hz) ---- */
    float k = expf(-2.0f * PI_F * 200.0f / (float)a->p.sample_rate);
    double acc = 0.0;
    float x1 = a->hp_x, y1 = a->hp_y;
    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i] / 32768.0f;
        float y = k * (y1 + x - x1);
        x1 = x;
        y1 = y;
        acc += (double)y * y;
    }
    a->hp_x = x1;
    a->hp_y = y1;
    float frame_db = 10.0f * log10f((float)(acc / n) + 1e-12f);

    /* ---- the speech level: the loud frames of this over ---- */
    bool first = false;
    if (frame_db > AGC_FLOOR_DB && (!a->have_level || frame_db > a->level_db - AGC_WINDOW_DB)) {
        /* A pause between words: frames well under the speech level, for less
         * than AGC_HOLD_MS. The level and the gain stay where they are: the
         * noise of a weak station that fills the pause is not pulled up, and
         * does not breathe with the speech. Quieter for longer is a talker
         * that has gone quieter, and is followed. */
        bool low = a->have_level && frame_db < a->level_db - AGC_PAUSE_DB;
        a->quiet_ms = low ? a->quiet_ms + n * 1000 / a->p.sample_rate : 0;
        if (low && a->quiet_ms < AGC_HOLD_MS)
            return;
        if (!a->have_level) {
            a->level_db = frame_db;
            a->have_level = true;
            first = true;
        } else {
            float c = frame_db > a->level_db ? AGC_ATTACK : AGC_RELEASE;
            a->level_db += (frame_db - a->level_db) * c;
        }
        float want = a->p.target_db - a->level_db;
        if (want > a->p.max_gain_db) want = a->p.max_gain_db;
        if (want < a->p.min_gain_db) want = a->p.min_gain_db;
        if (first)                          /* a new talker: no ramp from the last one */
            a->gain_db = want;
        else if (want < a->gain_db)
            a->gain_db = want < a->gain_db - AGC_DOWN_DB ? a->gain_db - AGC_DOWN_DB : want;
        else
            a->gain_db = want > a->gain_db + AGC_UP_DB ? a->gain_db + AGC_UP_DB : want;
        a->sum_in_db   += frame_db;
        a->sum_gain_db += a->gain_db;
        a->measured++;
    }
}

/* Apply the gain, ramped across the frame so a gain step never clicks. */
void agc_apply(agc_t *a, int16_t *pcm, int n)
{
    if (!a->p.enabled || n <= 0)
        return;
    float g0 = a->applied, g1 = powf(10.0f, a->gain_db / 20.0f);
    for (int i = 0; i < n; i++) {
        float g = g0 + (g1 - g0) * (float)(i + 1) / (float)n;
        float v = soft_clip((float)pcm[i] / 32768.0f * g, a->knee, a->ceil) * 32767.0f;
        pcm[i] = (int16_t)lrintf(v);
    }
    a->applied = g1;
}

/* ------------------------------------------------------------------ */
/* the transmit shaper                                                 */

void txshape_init(txshape_t *t, int sample_rate, bool preemphasis, float limit_db)
{
    memset(t, 0, sizeof *t);
    t->preemphasis = preemphasis;
    t->limit = powf(10.0f, limit_db / 20.0f);
    if (t->limit > 1.0f) t->limit = 1.0f;
    /* y[n] = x[n] - a x[n-1]: rises 6 dB/octave from a 300 Hz corner, scaled to
     * unity at 1 kHz (-8 dB at 300 Hz, +9 dB at 3 kHz at 16 kHz sampling). */
    t->a = expf(-2.0f * PI_F * 300.0f / (float)sample_rate);
    float w = 2.0f * PI_F * 1000.0f / (float)sample_rate;
    t->norm = 1.0f / sqrtf(1.0f + t->a * t->a - 2.0f * t->a * cosf(w));
}

void txshape_ahead(txshape_t *t, int sample_rate, bool emph)
{
    t->ahead = true;
    t->emph = emph && !t->preemphasis;      /* in software: the audio itself is measured */
    t->g = 1.0f;
    for (int i = 0; i < TXSHAPE_AHEAD; i++)
        t->need[i] = 1.0f;
    /* down: most of the way within the look-ahead; up: 60 ms */
    t->att = 1.0f - expf(-4.0f / (float)TXSHAPE_AHEAD);
    t->rel = 1.0f - expf(-1.0f / (0.060f * (float)sample_rate));
}

void txshape_reset(txshape_t *t)
{
    t->x1 = t->d1 = 0.0f;
    t->g = 1.0f;
    t->pos = 0;
    for (int i = 0; i < TXSHAPE_AHEAD; i++) {
        t->buf[i] = 0.0f;
        t->need[i] = 1.0f;
    }
}

/* The look-ahead limiter. Every sample says what gain it needs to stay under
 * the ceiling; the gain is brought down to the lowest of the next 5 ms before
 * that sample goes out, and comes back up slowly. A peak is not clipped: the
 * gain around it is turned down, which is not heard as distortion. */
static void txshape_limit(txshape_t *t, int16_t *pcm, int n)
{
    float lim = t->limit * 0.98f;
    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i] / 32768.0f, v = x;
        if (t->preemphasis) {
            v = (x - t->a * t->x1) * t->norm;
            t->x1 = x;
        }
        float m = fabsf(v);
        if (t->emph) {                      /* as the radio's pre-emphasis makes it */
            m = fabsf((v - t->a * t->d1) * t->norm);
            t->d1 = v;
        }
        float out = t->buf[t->pos];
        t->buf[t->pos] = v;
        t->need[t->pos] = m > lim ? lim / m : 1.0f;
        t->pos = (t->pos + 1) % TXSHAPE_AHEAD;
        float want = 1.0f;
        for (int k = 0; k < TXSHAPE_AHEAD; k++)
            if (t->need[k] < want)
                want = t->need[k];
        t->g += (want - t->g) * (want < t->g ? t->att : t->rel);
        float y = out * t->g;
        if (!t->emph) {                     /* what is left over: a soft clip */
            float knee = 0.9f * t->limit, ym = fabsf(y);
            if (ym > knee) {
                float r = knee + (t->limit - knee) * tanhf((ym - knee) / (t->limit - knee));
                y = y < 0 ? -r : r;
            }
        }
        if (y > 1.0f) y = 1.0f;
        if (y < -1.0f) y = -1.0f;
        pcm[i] = (int16_t)lrintf(y * 32767.0f);
    }
}

void txshape_process(txshape_t *t, int16_t *pcm, int n)
{
    if (t->ahead) {
        txshape_limit(t, pcm, n);
        return;
    }
    if (!t->preemphasis && t->limit >= 1.0f)
        return;                             /* nothing to do: the audio is not touched */
    float lim = t->limit, knee = 0.8f * lim;
    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i] / 32768.0f, v = x;
        if (t->preemphasis) {
            v = (x - t->a * t->x1) * t->norm;
            t->x1 = x;
        }
        float m = fabsf(v);
        if (m > knee) {
            float y = knee + (lim - knee) * tanhf((m - knee) / (lim - knee));
            v = v < 0 ? -y : y;
        }
        pcm[i] = (int16_t)lrintf(v * 32767.0f);
    }
}

/* ---- the transmit compressor ---- */

#define COMP_KNEE_DB 6.0f

void txcomp_init(txcomp_t *c, int sample_rate, float ratio, float threshold_db, float makeup_db)
{
    memset(c, 0, sizeof *c);
    c->on = ratio > 1.0f;
    c->thr_db = threshold_db;
    c->slope = ratio > 1.0f ? 1.0f - 1.0f / ratio : 0.0f;
    c->makeup_db = makeup_db;
    c->att = 1.0f - expf(-1.0f / (0.005f * (float)sample_rate));
    c->rel = 1.0f - expf(-1.0f / (0.150f * (float)sample_rate));
}

void txcomp_reset(txcomp_t *c) { c->env = 0.0f; }

/* Feed-forward, on the envelope of the speech (5 ms up, 150 ms down), with a
 * soft knee of 6 dB around the threshold. */
void txcomp_process(txcomp_t *c, int16_t *pcm, int n)
{
    if (!c->on)
        return;
    for (int i = 0; i < n; i++) {
        float x = (float)pcm[i] / 32768.0f, m = fabsf(x);
        c->env += (m - c->env) * (m > c->env ? c->att : c->rel);
        float l = 20.0f * log10f(c->env + 1e-9f), over = l - c->thr_db, gr = 0.0f;
        if (over >= COMP_KNEE_DB / 2)
            gr = -c->slope * over;
        else if (over > -COMP_KNEE_DB / 2) {
            float k = over + COMP_KNEE_DB / 2;
            gr = -c->slope * k * k / (2.0f * COMP_KNEE_DB);
        }
        float y = x * powf(10.0f, (gr + c->makeup_db) / 20.0f);
        if (y > 1.0f) y = 1.0f;
        if (y < -1.0f) y = -1.0f;
        pcm[i] = (int16_t)lrintf(y * 32767.0f);
    }
}
