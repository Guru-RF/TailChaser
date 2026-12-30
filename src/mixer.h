/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — the sound card's mixer: a flat, unprocessed path at the levels
 * of the configuration.
 *
 * Two codecs are known:
 *
 *   WM8960 (the audio HAT, the repeater board): "Headphone" to the radio,
 *     "Capture" from it; ALC, de-emphasis and the ADC high-pass off.
 *   TI TLV320AIC3204 (the RF.Guru Pi Zero hotspot HAT, card "audiosense-pi"):
 *     the radio's audio comes in on IN1_L and goes to the left ADC, the left
 *     DAC goes out on line-out LOL. Everything else is switched off. The
 *     codec starts with all its routes off, so without this there is no audio.
 *
 * [audio] capture_pct and playback_pct are 0..100 on both. What a per cent
 * is, in dB, differs (mixer_capture_db / mixer_playback_db): the measurement
 * of the input level in the admin portal works in dB.
 *
 * Any other card is left alone.
 */
#ifndef SMARTSPOT_MIXER_H
#define SMARTSPOT_MIXER_H

#include <stddef.h>

#include <stdbool.h>

typedef enum { MIXER_OTHER = 0, MIXER_WM8960, MIXER_TLV320 } mixer_kind_t;

/* The card's name as ALSA reports it ("?" if it cannot be opened), and which
 * of the codecs above it is. */
mixer_kind_t mixer_card_kind(const char *card, char *name_out, size_t cap);
const char  *mixer_kind_name(mixer_kind_t kind);

/* card e.g. "hw:0". playback_pct/capture_pct are 0..100; below zero leaves
 * that level as it is. playback_pct 0 also switches the output off (a
 * receiver never drives its transmit input). line_gain_db: the TLV320's
 * line-out driver behind the converter, -6..12 dB ([audio] line_gain_db);
 * the WM8960 has none.
 * Returns 0 if the card opened (individual controls are best-effort and
 * logged), -1 if the card could not be opened at all or is not one we know. */
int mixer_apply_raw_audio(const char *card, mixer_kind_t kind, int playback_pct, int capture_pct,
                          int line_gain_db);

/* One level at run time (0..100): the admin portal's input level measurement
 * and its output level control. 0 on success, -1 if it could not be set. */
int mixer_set_capture(const char *card, mixer_kind_t kind, int capture_pct);
int mixer_set_playback(const char *card, mixer_kind_t kind, int playback_pct);

/* What a level is in dB of gain, and the level for a gain (the nearest one,
 * 0..100). No sound card is touched: these only know the codecs' scales.
 *   WM8960  capture: "Capture" 0..63, -17.25 dB + 0.75 dB a step
 *           playback: "Headphone" 0..127, +6 dB at 127, 1 dB a step
 *   TLV320  capture: the microphone amplifier, 0..33 dB, 0.33 dB a per cent
 *           playback: the DAC, 100 = 0 dB, 0.5 dB a per cent */
float mixer_capture_db(mixer_kind_t kind, int pct);
int   mixer_capture_pct(mixer_kind_t kind, float db);
float mixer_playback_db(mixer_kind_t kind, int pct);

/* Derive the control card ("hw:N") from an ALSA device string ("plughw:N"). */
void mixer_card_from_device(const char *dev, char *out, size_t cap);

#endif /* SMARTSPOT_MIXER_H */
