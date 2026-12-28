/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
#include "advice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void advice_meas_reset(advice_meas_t *m)
{
    memset(m, 0, sizeof *m);
    m->speech_db = -120.0f;
    m->dev_hz = -1.0f;
    m->width_hz = -1.0f;
}

void advice_line(const advice_meas_t *m, char *out, size_t n)
{
    int k = snprintf(out, n, ADVICE_LINE_PREFIX "voice=%d speech=%.1f clip=%d dev=%.0f width=%.0f",
                     m->voice ? 1 : 0, m->have_speech ? (double)m->speech_db : -120.0, m->clip ? 1 : 0,
                     (double)m->dev_hz, (double)m->width_hz);
    if (m->blocked && k > 0 && (size_t)k < n)
        snprintf(out + k, n - (size_t)k, " blocked=1 open=%d voiced=%d level=%.1f tone=%d silence=%d", m->open_ms,
                 m->voiced_ms, (double)m->level_db, m->tone ? 1 : 0, m->silent ? 1 : 0);
}

static bool field(const char *line, const char *key, float *v)
{
    size_t kl = strlen(key);
    for (const char *p = line; (p = strstr(p, key)) != NULL; p += kl) {
        if ((p == line || p[-1] == ' ') && p[kl] == '=') {
            char *end;
            float f = strtof(p + kl + 1, &end);
            if (end == p + kl + 1)
                return false;
            *v = f;
            return true;
        }
    }
    return false;
}

bool advice_parse(const char *line, advice_meas_t *m)
{
    if (strncmp(line, ADVICE_LINE_PREFIX, strlen(ADVICE_LINE_PREFIX)) != 0)
        return false;
    advice_meas_reset(m);
    float v;
    if (field(line, "voice", &v)) m->voice = v != 0.0f;
    if (field(line, "speech", &v) && v > -119.0f) {
        m->speech_db = v;
        m->have_speech = true;
    }
    if (field(line, "clip", &v))  m->clip = v != 0.0f;
    if (field(line, "dev", &v))   m->dev_hz = v;
    if (field(line, "width", &v)) m->width_hz = v;
    if (field(line, "blocked", &v) && v != 0.0f) {
        m->blocked = true;
        if (field(line, "open", &v))   m->open_ms = (int)v;
        if (field(line, "voiced", &v)) m->voiced_ms = (int)v;
        m->level_db = field(line, "level", &v) ? v : 0.0f;
        if (field(line, "tone", &v))   m->tone = v != 0.0f;
        if (field(line, "silence", &v)) m->silent = v != 0.0f;
    }
    return true;
}

void advice_hist_text(const advice_hist_t *h, const char *name, char *out, size_t n)
{
    size_t o = (size_t)snprintf(out, n, "%s", name);
    int first = h->n < ADVICE_HIST ? 0 : h->pos;
    for (int i = 0; i < h->n && o < n; i++)
        o += (size_t)snprintf(out + o, n - o, " %.1f", (double)h->v[(first + i) % ADVICE_HIST]);
}

bool advice_hist_read(const char *line, char *name, size_t name_n, advice_hist_t *h)
{
    /* the name may have spaces ("receiver 2"): it is all before the first number */
    memset(h, 0, sizeof *h);
    const char *p = line, *end_name = NULL;
    while (*p) {
        if (*p == ' ' && (p[1] == '-' || (p[1] >= '0' && p[1] <= '9'))) {
            end_name = p;
            break;
        }
        p++;
    }
    if (!end_name || end_name == line)
        return false;
    snprintf(name, name_n, "%.*s", (int)(end_name - line), line);
    p = end_name;
    while (*p) {
        char *e;
        float f = strtof(p, &e);
        if (e == p)
            break;
        advice_hist_add(h, f);
        p = e;
    }
    return h->n > 0;
}

void advice_hist_add(advice_hist_t *h, float v)
{
    h->v[h->pos] = v;
    h->pos = (h->pos + 1) % ADVICE_HIST;
    if (h->n < ADVICE_HIST)
        h->n++;
}

static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

bool advice_hist_median(const advice_hist_t *h, int min_n, float *out)
{
    if (!h || h->n < min_n || h->n == 0)
        return false;
    float s[ADVICE_HIST];
    memcpy(s, h->v, sizeof(float) * (size_t)h->n);
    qsort(s, (size_t)h->n, sizeof s[0], cmp_float);
    *out = h->n % 2 ? s[h->n / 2] : 0.5f * (s[h->n / 2 - 1] + s[h->n / 2]);
    return true;
}

advice_kind_t advice_judge(const advice_config_t *c, const advice_meas_t *m, const advice_hist_t *usual,
                           const advice_hist_t *own_width, char *why, size_t why_n)
{
    if (why_n) why[0] = '\0';
    float med;
    if (m->blocked) {
        /* the gate kept it off: a voice too weak to pass, or noise? */
        bool known = advice_hist_median(usual, ADVICE_HIST_MIN, &med);
        if (c->blocked_s > 0 && c->low_db > 0.0f && m->open_ms > c->blocked_s * 1000 && !m->tone && !m->silent &&
            known && m->level_db < med - c->low_db) {
            snprintf(why, why_n, "%.1f s kept off, a voice in it too weak to pass: %.0f dBFS, the usual speech here %.0f dBFS",
                     m->open_ms / 1000.0, (double)m->level_db, (double)med);
            return ADVICE_LOW;
        }
        if (m->tone)
            snprintf(why, why_n, "%.1f s kept off: a tone", m->open_ms / 1000.0);
        else if (m->silent)
            snprintf(why, why_n, "%.1f s kept off: near silence, a carrier with nothing on it", m->open_ms / 1000.0);
        else if (!known)
            snprintf(why, why_n, "%.1f s kept off at %.0f dBFS, the usual level not known yet (%d of %d overs)",
                     m->open_ms / 1000.0, (double)m->level_db, usual ? usual->n : 0, ADVICE_HIST_MIN);
        else
            snprintf(why, why_n, "%.1f s kept off at %.0f dBFS, the usual speech here %.0f dBFS: noise, not a weak voice",
                     m->open_ms / 1000.0, (double)m->level_db, (double)med);
        return ADVICE_NONE;
    }
    if (!m->voice) {
        snprintf(why, why_n, "too little voice to judge");
        return ADVICE_NONE;
    }
    /* too wide first: the other two follow from it on a narrow receiver */
    if (c->wide_hz > 0 && m->dev_hz >= 0.0f && m->dev_hz > (float)c->wide_hz) {
        snprintf(why, why_n, "peak deviation %.0f Hz, more than %d", (double)m->dev_hz, c->wide_hz);
        return ADVICE_WIDE;
    }
    if (m->width_hz > 0.0f) {
        float own;
        if (c->wide_margin_hz > 0 && advice_hist_median(own_width, 3, &own)) {
            if (m->width_hz > own + (float)c->wide_margin_hz) {
                snprintf(why, why_n, "%.1f kHz wide on the SDR's waterfall, our own transmitter %.1f kHz",
                         (double)m->width_hz / 1000.0, (double)own / 1000.0);
                return ADVICE_WIDE;
            }
        } else if (c->wide_width_hz > 0 && m->width_hz > (float)c->wide_width_hz) {
            snprintf(why, why_n, "%.1f kHz wide on the SDR's waterfall, more than %.1f",
                     (double)m->width_hz / 1000.0, c->wide_width_hz / 1000.0);
            return ADVICE_WIDE;
        }
    }
    if (m->clip) {
        snprintf(why, why_n, "it reached full scale at the sound card with its speech at %.0f dBFS",
                 (double)m->speech_db);
        return ADVICE_CLIP;
    }
    if (c->low_db > 0.0f && m->have_speech && advice_hist_median(usual, ADVICE_HIST_MIN, &med) &&
        m->speech_db < med - c->low_db) {
        snprintf(why, why_n, "speech %.0f dBFS, the usual here %.0f dBFS", (double)m->speech_db, (double)med);
        return ADVICE_LOW;
    }
    /* all is well: the figures it was judged on */
    size_t o = 0;
    if (m->have_speech && advice_hist_median(usual, ADVICE_HIST_MIN, &med))
        o += (size_t)snprintf(why, why_n, "speech %.0f dBFS, the usual here %.0f dBFS", (double)m->speech_db, (double)med);
    else if (m->have_speech)
        o += (size_t)snprintf(why, why_n, "speech %.0f dBFS, the usual level not known yet (%d of %d overs)",
                              (double)m->speech_db, usual ? usual->n : 0, ADVICE_HIST_MIN);
    else
        o += (size_t)snprintf(why, why_n, "no speech level");
    if (o < why_n && m->dev_hz >= 0.0f)
        o += (size_t)snprintf(why + o, why_n - o, ", peak deviation %.0f Hz", (double)m->dev_hz);
    float own;
    if (o < why_n && m->width_hz > 0.0f) {
        if (advice_hist_median(own_width, 3, &own))
            snprintf(why + o, why_n - o, ", %.1f kHz wide, our own transmitter %.1f kHz", (double)m->width_hz / 1000.0,
                     (double)own / 1000.0);
        else
            snprintf(why + o, why_n - o, ", %.1f kHz wide (our own transmitter seen %d of 3 times)",
                     (double)m->width_hz / 1000.0, own_width ? own_width->n : 0);
    }
    return ADVICE_NONE;
}

const char *advice_name(advice_kind_t k)
{
    return k == ADVICE_WIDE ? "wide" : k == ADVICE_CLIP ? "clip" : k == ADVICE_LOW ? "low" : "none";
}

const char *advice_morse(advice_kind_t k)
{
    return k == ADVICE_WIDE ? "WIDE" : k == ADVICE_CLIP ? "CLIP" : k == ADVICE_LOW ? "LOW" : "";
}

const char *advice_words(advice_kind_t k)
{
    return k == ADVICE_WIDE ? "its signal is too wide"
         : k == ADVICE_CLIP ? "its audio clips"
         : k == ADVICE_LOW  ? "its audio is too low" : "nothing";
}
