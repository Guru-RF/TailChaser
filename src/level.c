/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
#include "level.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void level_start(level_t *l, int sample_rate, int frame_ms, int seconds)
{
    memset(l, 0, sizeof *l);
    vad_params_t p;
    vad_default_params(&p);
    p.sample_rate = sample_rate;
    /* the gain may be far too low when this starts: a quiet voice is one too */
    p.min_level_db = -72.0f;
    vad_init(&l->vad, &p);
    if (seconds < LEVEL_MIN_SECONDS) seconds = LEVEL_MIN_SECONDS;
    if (seconds > LEVEL_MAX_SECONDS) seconds = LEVEL_MAX_SECONDS;
    l->seconds = seconds;
    l->frame_ms = frame_ms > 0 ? frame_ms : 20;
    l->now_db = -120.0f;
    l->running = true;
}

bool level_frame(level_t *l, const int16_t *pcm, int n)
{
    if (!l->running || n <= 0 || n > VAD_MAX_FRAME)
        return false;
    vad_frame_t f;
    vad_process(&l->vad, pcm, n, &f);
    double s = 0.0, ss = 0.0;
    for (int i = 0; i < n; i++) {
        int v = pcm[i], a = abs(v);
        s += v;
        ss += (double)v * v;
        if (a > l->peak) l->peak = a;
        if (a >= 32700) l->clipped++;
    }
    l->sum += s;
    l->sumsq += ss;
    l->n += n;
    if (f.voiced) {
        l->v_sum += s;
        l->v_sumsq += ss;
        l->v_n += n;
        l->voiced_frames++;
    }
    l->now_db = (float)(10.0 * log10(ss / n / (32768.0 * 32768.0) + 1e-12));
    l->frames++;
    if (l->frames * l->frame_ms >= l->seconds * 1000)
        l->running = false;
    return !l->running;
}

/* dBFS RMS of a sum of squares, with the offset of the whole recording taken
 * out (a sound card's input is seldom exactly at zero). */
static float rms_db(double sumsq, long n, double mean)
{
    if (n <= 0)
        return -120.0f;
    double p = sumsq / (double)n - mean * mean;
    if (p < 1e-3) p = 1e-3;
    return (float)(10.0 * log10(p / (32768.0 * 32768.0)));
}

void level_report(const level_t *l, level_report_t *r)
{
    memset(r, 0, sizeof *r);
    double mean = l->n > 0 ? l->sum / (double)l->n : 0.0;
    r->seconds    = l->seconds;
    r->elapsed_ms = l->frames * l->frame_ms;
    r->voiced_ms  = l->voiced_frames * l->frame_ms;
    r->need_ms    = l->seconds * 1000 / 6;      /* 5 s of voice in half a minute */
    r->speech_db  = rms_db(l->v_sumsq, l->v_n, mean);
    r->all_db     = rms_db(l->sumsq, l->n, mean);
    r->peak_db    = (float)(20.0 * log10((l->peak > 0 ? l->peak : 1) / 32768.0));
    r->now_db     = l->now_db;
    r->clipped    = l->clipped;
    if (l->running) {
        r->verdict = LEVEL_RUNNING;
        return;
    }
    bool clip = l->clipped >= LEVEL_CLIP_SAMPLES;
    if (!clip && r->all_db < LEVEL_SILENCE_DB && r->peak_db < LEVEL_SILENCE_DB + 20.0f) {
        r->verdict = LEVEL_NO_AUDIO;
        return;
    }
    if (r->voiced_ms < r->need_ms && !clip) {
        r->verdict = LEVEL_NO_VOICE;
        return;
    }
    float change = LEVEL_TARGET_DB - r->speech_db;
    if (r->voiced_ms < r->need_ms)              /* clipped so hard that no voice was found */
        change = -LEVEL_CLIP_STEP_DB;
    if (r->peak_db + change > LEVEL_PEAK_DB)
        change = LEVEL_PEAK_DB - r->peak_db;
    if (clip && change > -LEVEL_CLIP_STEP_DB)
        change = -LEVEL_CLIP_STEP_DB;
    r->change_db = change;
    r->verdict = clip ? LEVEL_CLIPPED : change > LEVEL_GOOD_DB ? LEVEL_WEAK
               : change < -LEVEL_GOOD_DB ? LEVEL_LOUD : LEVEL_GOOD;
    if (r->verdict == LEVEL_GOOD)
        r->change_db = 0.0f;
}

const char *level_verdict_name(level_verdict_t v)
{
    switch (v) {
    case LEVEL_RUNNING:   return "measuring";
    case LEVEL_GOOD:      return "good";
    case LEVEL_WEAK:      return "too weak";
    case LEVEL_LOUD:      return "too loud";
    case LEVEL_CLIPPED:   return "clipped";
    case LEVEL_NO_AUDIO:  return "no audio";
    case LEVEL_NO_VOICE:  return "no voice";
    case LEVEL_CANCELLED: return "cancelled";
    default:              return "none";
    }
}
