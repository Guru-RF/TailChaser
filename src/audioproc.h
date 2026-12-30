/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — what is done to the audio itself.
 *
 * Two small processors, both pure (no I/O), both working on 20 ms frames:
 *
 *   agc_t      the normaliser on RECEIVED audio. Stations arrive anywhere
 *              between -55 and -15 dBFS depending on their deviation, their
 *              microphone and the receiver's sound card. Before the audio goes
 *              to the talkgroup (and to the repeater's transmitter) every over
 *              is brought to the same speech level, so that all repeaters on a
 *              reflector sound equally loud.
 *
 *   txcomp_t   a compressor for the speech that is transmitted: its loud
 *              parts are turned down and the whole is brought up again, so
 *              that speech sounds louder at the same peak deviation.
 *
 *   txshape_t  the last step before the transmitter's sound card: optional
 *              6 dB/octave pre-emphasis (for a radio whose own pre-emphasis is
 *              bypassed) and a limiter, so that nothing drives the modulator
 *              harder than `limit_db`. The limiter is a soft clip, or a
 *              look-ahead limiter that turns the gain down just before a peak
 *              and can measure the peaks as the radio's pre-emphasis will
 *              make them.
 */
#ifndef TAILCHASER_AUDIOPROC_H
#define TAILCHASER_AUDIOPROC_H

#include <stdbool.h>
#include <stdint.h>

/* ---- the normaliser ---- */

typedef struct {
    bool  enabled;
    int   sample_rate;
    float target_db;        /* level the loud parts of speech are brought to (dBFS RMS) */
    float max_gain_db;      /* a weak station is amplified by this much at most        */
    float min_gain_db;      /* a hot one is attenuated by this much at most (negative) */
    float peak_db;          /* the ceiling: no sample comes above it (dBFS, -12..0)    */
} agc_params_t;

typedef struct {
    agc_params_t p;
    bool   have_level;      /* a level was measured in this over        */
    float  level_db;        /* the speech level: follows the loud frames */
    float  gain_db;         /* gain aimed at                             */
    float  applied;         /* linear gain at the end of the last frame  */
    float  ceil, knee;      /* the soft clip: the ceiling, where it starts (linear) */
    int    quiet_ms;        /* how long the frames have come out under the target   */
    float  hp_x, hp_y;      /* measuring filter (hum, CTCSS leak)        */
    /* statistics of the over, for the log */
    double sum_in_db, sum_gain_db;
    int    measured;
} agc_t;

void  agc_default_params(agc_params_t *p);
void  agc_init(agc_t *a, const agc_params_t *p);
/* A new over: the level of the previous talker says nothing about this one.
 * The gain is kept as the starting point until the first loud frame. */
void  agc_begin_over(agc_t *a);
/* One frame, in place. */
void  agc_process(agc_t *a, int16_t *pcm, int n);
/* The same in two steps, for look-ahead: measure the newest frame, apply the
 * gain to one from a little earlier — the gain is already down when a loud
 * passage arrives, instead of a moment after. */
void  agc_measure(agc_t *a, const int16_t *pcm, int n);
void  agc_apply(agc_t *a, int16_t *pcm, int n);
/* Averages over the frames measured since agc_begin_over(); false if none. */
bool  agc_over_stats(const agc_t *a, float *in_db, float *gain_db);

/* ---- de-emphasis: for audio taken straight from a discriminator ----
 *
 * 6 dB per octave down from 300 Hz, with 1 kHz left where it was. */
typedef struct { float a, gain, y; } deemph_t;

void deemph_init(deemph_t *d, int sample_rate);
void deemph_process(deemph_t *d, int16_t *pcm, int n);

/* ---- the voice band: what an SA818's own filters do, in software ----
 *
 * For a radio whose high-pass and low-pass are bypassed ([radio]
 * filter_highpass / filter_lowpass = 1): 4th-order Butterworth, 300 Hz up
 * and 3000 Hz down, each only when asked for. */
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } band_sec_t;
typedef struct { band_sec_t sec[4]; int n; } band_t;

void band_init(band_t *b, int sample_rate, bool highpass, bool lowpass);
void band_process(band_t *b, int16_t *pcm, int n);
void band_reset(band_t *b);

/* ---- a signal meter from the noise ----
 *
 * An FM receiver hisses, and the stronger the signal the less it does. Above
 * the speech band (5.5 kHz and up) there is nothing but that hiss, so its
 * level tells how strong the station is — for a receiver that has no RSSI
 * output. Wants the audio as the discriminator gives it: before any
 * de-emphasis or low-pass. */
typedef struct {
    float b0[2], b1[2], b2[2], a1[2], a2[2], z1[2], z2[2];
    float db;               /* smoothed level in the band, dBFS */
    bool  have;
} noisemeter_t;

void  noisemeter_init(noisemeter_t *m, int sample_rate, int above_hz);
float noisemeter_process(noisemeter_t *m, const int16_t *pcm, int n);     /* the smoothed level */
/* 0..100 between the level without a signal and the one at full quieting. */
float noisemeter_siglev(float db, float open_db, float full_db);

/* ---- a level meter: how loud was the speech of an over ----
 *
 * The RMS of the frames that carry sound (above -50 dBFS), pauses left out —
 * one number that compares an over from the receiver with one from the
 * talkgroup. */
typedef struct {
    double sum;             /* of the mean squares of the frames counted */
    int    frames;
    int    peak;
} lvl_t;

void  lvl_reset(lvl_t *l);
void  lvl_add(lvl_t *l, const int16_t *pcm, int n);
float lvl_db(const lvl_t *l);       /* dBFS RMS; -120 when nothing was heard */
float lvl_peak_db(const lvl_t *l);

/* ---- the transmit shaper ---- */

#define TXSHAPE_AHEAD 80         /* look-ahead: 5 ms at 16 kHz */

typedef struct {
    bool  preemphasis;
    float limit;            /* linear ceiling, 0..1 */
    float a, norm;          /* pre-emphasis coefficient and its 1 kHz normalisation */
    float x1;
    /* the look-ahead limiter */
    bool  ahead;            /* in place of the soft clip                           */
    bool  emph;             /* peaks measured after a pre-emphasis (the radio's)   */
    float d1;               /* that pre-emphasis' last input                       */
    float buf[TXSHAPE_AHEAD], need[TXSHAPE_AHEAD];   /* delay line, gain each needs */
    int   pos;
    float g, att, rel;      /* the gain, and how fast it goes down / back up       */
} txshape_t;

void txshape_init(txshape_t *t, int sample_rate, bool preemphasis, float limit_db);
/* The look-ahead limiter in place of the soft clip; emph = the radio makes its
 * own pre-emphasis, and the ceiling holds for the audio as it makes it (at
 * 1 kHz the same as without). Adds TXSHAPE_AHEAD samples of delay. */
void txshape_ahead(txshape_t *t, int sample_rate, bool emph);
void txshape_process(txshape_t *t, int16_t *pcm, int n);
void txshape_reset(txshape_t *t);   /* the transmitter is off: forget the delay line */

/* ---- the transmit compressor ---- */

typedef struct {
    bool  on;
    float thr_db;           /* above this envelope level the gain goes down...      */
    float slope;            /* ...by this much per dB (1 - 1/ratio)                 */
    float makeup_db;        /* and everything comes up by this                      */
    float att, rel;         /* the envelope: 5 ms up, 150 ms down                   */
    float env;
} txcomp_t;

void txcomp_init(txcomp_t *c, int sample_rate, float ratio, float threshold_db, float makeup_db);
void txcomp_process(txcomp_t *c, int16_t *pcm, int n);
void txcomp_reset(txcomp_t *c);

#endif /* TAILCHASER_AUDIOPROC_H */
