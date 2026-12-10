/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — the input level: how loud a station comes out of the receiver
 * into the sound card, and how much the sound card's input gain has to change.
 *
 * Somebody transmits on the node's frequency and talks for half a minute.
 * Every 20 ms frame from the sound card is looked at as it comes, before any
 * filter or gain of ours:
 *
 *   - the highest sample, and how many samples sit at full scale (clipping);
 *   - whether there is a voice in the frame (the gate's detector, vad.c);
 *   - the power of the frames with a voice in them: the speech level.
 *
 * What the gain is set for:
 *
 *   speech at LEVEL_TARGET_DB (-24 dBFS RMS). The peaks of a voice on FM are
 *     some 10 to 12 dB above that, so around -13 dBFS, and a station that
 *     deviates twice as much as it should (+6 dB) still fits.
 *   no peak above LEVEL_PEAK_DB (-9 dBFS) after the change: when this
 *     talker's peaks are higher than usual, they decide, not the average.
 *
 * That leaves the loudness to the normaliser ([audio] normalize_target_db,
 * -20 dBFS: 4 dB of gain for this talker), which is what it is for. The
 * hardware gain is only about room: under the converter's ceiling, and far
 * above its noise (16 bits: 60 dB under this speech level).
 *
 * A measurement is refused when there was nothing to measure: no audio at
 * all (squelch closed, no cable), or audio without a voice in it (noise, a
 * carrier, a tone). After clipping the true level is not known: the gain
 * goes down by at least LEVEL_CLIP_STEP_DB and the page asks to measure again.
 *
 * No sound card here: this only counts. main.c turns the dB into a mixer
 * setting (mixer.h) and saves it.
 */
#ifndef TAILCHASER_LEVEL_H
#define TAILCHASER_LEVEL_H

#include <stdbool.h>
#include <stdint.h>

#include "vad.h"

#define LEVEL_TARGET_DB     (-24.0f)    /* speech, dBFS RMS over the frames with a voice    */
#define LEVEL_PEAK_DB       (-9.0f)     /* no sample above this after the change            */
#define LEVEL_GOOD_DB       1.5f        /* closer than this: left as it is                  */
#define LEVEL_CLIP_STEP_DB  10.0f       /* after clipping: down by at least this            */
#define LEVEL_CLIP_SAMPLES  8           /* this many samples at full scale is clipping      */
#define LEVEL_SILENCE_DB    (-66.0f)    /* everything under this: nothing came in at all    */
#define LEVEL_SECONDS       30
#define LEVEL_MIN_SECONDS   5
#define LEVEL_MAX_SECONDS   120

typedef enum {
    LEVEL_NONE = 0,     /* nothing measured yet                                 */
    LEVEL_RUNNING,
    LEVEL_GOOD,         /* within LEVEL_GOOD_DB: nothing to change              */
    LEVEL_WEAK,         /* the gain has to go up                                */
    LEVEL_LOUD,         /* ...down                                              */
    LEVEL_CLIPPED,      /* ...down, and measure again                           */
    LEVEL_NO_AUDIO,     /* refused: silence                                     */
    LEVEL_NO_VOICE,     /* refused: audio, but no voice in it                   */
    LEVEL_CANCELLED,
} level_verdict_t;

typedef struct {
    level_verdict_t verdict;
    int   seconds;          /* how long the measurement takes                   */
    int   elapsed_ms;
    int   voiced_ms;        /* ...of which with a voice                         */
    int   need_ms;          /* voice needed for a result                        */
    float speech_db;        /* dBFS RMS over the frames with a voice            */
    float peak_db;          /* the highest sample, dBFS                         */
    float all_db;           /* dBFS RMS over everything                         */
    float now_db;           /* the last frame, for a meter on the page          */
    long  clipped;          /* samples at full scale                            */
    float change_db;        /* what the gain should change by                   */
} level_report_t;

typedef struct {
    vad_t  vad;
    bool   running;
    int    seconds, frames, voiced_frames, frame_ms;
    double sum, sumsq;              /* everything: the offset and the power     */
    double v_sum, v_sumsq;          /* the frames with a voice                  */
    long   n, v_n;
    int    peak;
    long   clipped;
    float  now_db;
} level_t;

void level_start(level_t *l, int sample_rate, int frame_ms, int seconds);
/* One frame from the sound card. True when the time is up. */
bool level_frame(level_t *l, const int16_t *pcm, int n);
/* Where it is, or what came out (verdict and change_db once it has ended). */
void level_report(const level_t *l, level_report_t *r);

const char *level_verdict_name(level_verdict_t v);

#endif
