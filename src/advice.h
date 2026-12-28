/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — advice to a station on the input ([advice]).
 *
 * A station that calls on a quiet repeater is told, once, when its audio
 * clips, is far quieter than the others here, or its signal is too wide:
 *
 *   clip  the over came in at full scale at the sound card while its speech
 *         was loud, and the input here is not too hot for everybody (no
 *         two of the ten overs before it clipped as well);
 *   low   its speech was [advice] low_db (10) or more under the usual level
 *         at this receiver: the median of the last ADVICE_HIST overs, once
 *         ADVICE_HIST_MIN of them are known; or the gate kept the opening off
 *         and it lasted longer than blocked_s (5 s), not a tone and not
 *         silence, its level low_db under that usual level — a voice too
 *         weak to be told from noise (hiss from a weak signal is louder than
 *         speech, a dead carrier is near silence). With the gain that low
 *         the voice detector may find no voice in it at all;
 *   wide  an SDR heard the over: one on this box's USB port measures the peak
 *         deviation (more than wide_hz, 3500 Hz), a web SDR its width on the
 *         waterfall (wider than our own transmitter there by wide_margin_hz,
 *         or, without our own transmitter to compare, than wide_width_hz).
 *
 * The receiver that heard the over measures; the node that transmits judges
 * and speaks. A receive site sends its figures for the over in the line of
 * text of the squelch message that closes it (RemoteTrx 2.8), as
 *   tailchaser:over voice=1 speech=-31.5 clip=0 dev=2400 width=11600
 * (dev and width only from an SDR, -1 = not measured), and for an opening its
 * gate kept off
 *   tailchaser:over voice=0 speech=-120.0 clip=0 dev=-1 width=-1 blocked=1 open=18860 voiced=160 level=-40.0 tone=0 silence=0
 * Pure: no I/O.
 */
#ifndef TAILCHASER_ADVICE_H
#define TAILCHASER_ADVICE_H

#include <stdbool.h>
#include <stddef.h>

#include "config.h"

#define ADVICE_LINE_PREFIX "tailchaser:over "
#define ADVICE_HIST       20    /* the usual level: the median of this many overs */
#define ADVICE_HIST_MIN    8    /* ...once this many are known                    */

typedef enum { ADVICE_NONE = 0, ADVICE_WIDE, ADVICE_CLIP, ADVICE_LOW } advice_kind_t;

/* What was measured of one over. */
typedef struct {
    bool  voice;            /* there was enough voice on it to judge it        */
    bool  have_speech;
    float speech_db;        /* its speech level at the sound card (dBFS RMS)   */
    bool  clip;             /* it came in at full scale, the site is not too hot */
    float dev_hz;           /* peak deviation (an SDR on USB), < 0 = not known */
    float width_hz;         /* width on a web SDR's waterfall, < 0 = not known */
    bool  blocked;          /* the gate kept it off; then also:                */
    int   open_ms;          /*   how long the squelch was open                 */
    int   voiced_ms;        /*   how much of it the voice detector called voiced */
    float level_db;         /*   its average level, pauses and all (dBFS)      */
    bool  tone;             /*   it was a tone (or DTMF)                       */
    bool  silent;           /*   near silence: a dead, full-quieting carrier   */
} advice_meas_t;

void advice_meas_reset(advice_meas_t *m);

/* The line a receiver sends, and reading it back. */
void advice_line(const advice_meas_t *m, char *out, size_t n);
bool advice_parse(const char *line, advice_meas_t *m);

/* The levels of the last overs at one receiver. */
typedef struct {
    float v[ADVICE_HIST];
    int   n, pos;
} advice_hist_t;

void advice_hist_add(advice_hist_t *h, float v);
bool advice_hist_median(const advice_hist_t *h, int min_n, float *out);

/* Kept over a restart: one line per history, "name v1 v2 ...", oldest first. */
void advice_hist_text(const advice_hist_t *h, const char *name, char *out, size_t n);
bool advice_hist_read(const char *line, char *name, size_t name_n, advice_hist_t *h);

/* What to tell the station, if anything. `usual` is this receiver's history
 * of speech levels, `own_width` the widths of our own transmitter on the web
 * SDR (NULL: none). `why` gets the figures, for the log. */
advice_kind_t advice_judge(const advice_config_t *c, const advice_meas_t *m, const advice_hist_t *usual,
                           const advice_hist_t *own_width, char *why, size_t why_n);

const char *advice_name(advice_kind_t k);       /* "clip", "low", "wide"             */
const char *advice_morse(advice_kind_t k);      /* "CLIP", "LOW", "WIDE"             */
const char *advice_words(advice_kind_t k);      /* "its audio clips", ... for the log */

#endif /* TAILCHASER_ADVICE_H */
