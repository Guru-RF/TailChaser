/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
#include "mixer.h"
#include "log.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <alsa/asoundlib.h>

/* A percentage as a control value, exactly the way `amixer set NAME N%` works
 * it out (alsa-utils rounds up) — so "77%" here is the very same register
 * value as "77%" in the script the node used before. */
static long pct_to_value(long min, long max, int pct)
{
    long v = (long)ceil(pct * (max - min) * 0.01 + min);
    return v < min ? min : v > max ? max : v;
}

/* Set a simple-mixer volume element (matches `amixer set 'NAME' pct%`).
 * Returns 0 on success, -1 if the control is missing / has no range / the set
 * call failed — so callers (the #09# auto-tune) don't claim a gain change that
 * never happened. */
static int set_simple_volume(snd_mixer_t *mix, const char *name, int pct, int playback)
{
    snd_mixer_selem_id_t *sid;
    snd_mixer_selem_id_alloca(&sid);
    snd_mixer_selem_id_set_index(sid, 0);
    snd_mixer_selem_id_set_name(sid, name);

    snd_mixer_elem_t *e = snd_mixer_find_selem(mix, sid);
    if (!e) {
        log_warn("mixer: control '%s' not found", name);
        return -1;
    }
    long min = 0, max = 0;
    int rc;
    if (playback) {
        if (snd_mixer_selem_get_playback_volume_range(e, &min, &max) < 0) {
            log_warn("mixer: '%s' has no playback volume range", name);
            return -1;
        }
        rc = snd_mixer_selem_set_playback_volume_all(e, pct_to_value(min, max, pct));
    } else {
        if (snd_mixer_selem_get_capture_volume_range(e, &min, &max) < 0) {
            log_warn("mixer: '%s' has no capture volume range", name);
            return -1;
        }
        rc = snd_mixer_selem_set_capture_volume_all(e, pct_to_value(min, max, pct));
    }
    if (rc < 0) {
        log_warn("mixer: failed to set '%s' = %d%%", name, pct);
        return -1;
    }
    log_info("mixer: %s -> %d%% (%ld of %ld..%ld)", name, pct, pct_to_value(min, max, pct), min, max);
    return 0;
}

/* ---- what a per cent is ---- */

/* WM8960 "Capture": 0..63. `amixer set N%` rounds up, and so do we. */
static long wm_capture_value(int pct) { return pct_to_value(0, 63, pct); }
/* TLV320: the microphone amplifier ("PGA Level") in 0.5 dB steps, 0..33 dB
 * for 0..100. 50 is 16.5 dB, which is what the receive sites were set to by
 * hand. The digital "ADC Level" after it stays at 0 dB: gain there cannot
 * keep the converter out of clipping. */
static long tlv_capture_value(int pct) { return lrint(pct * 0.66); }
/* TLV320: the DAC ("PCM Playback"), 0.5 dB a step with 0 dB at 127:
 * 100 is 0 dB, every per cent under it 0.5 dB less. */
static long tlv_playback_value(int pct) { return 127 - (100 - pct); }

float mixer_capture_db(mixer_kind_t kind, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (kind == MIXER_TLV320)
        return 0.5f * (float)tlv_capture_value(pct);
    return -17.25f + 0.75f * (float)wm_capture_value(pct);
}

int mixer_capture_pct(mixer_kind_t kind, float db)
{
    int best = 0;
    float miss = 1e9f;
    for (int pct = 0; pct <= 100; pct++) {
        float d = fabsf(mixer_capture_db(kind, pct) - db);
        if (d < miss - 1e-4f) {
            miss = d;
            best = pct;
        }
    }
    return best;
}

float mixer_playback_db(mixer_kind_t kind, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (kind == MIXER_TLV320)
        return 0.5f * (float)(tlv_playback_value(pct) - 127);
    return (float)pct_to_value(0, 127, pct) - 121.0f;       /* "Headphone": 0 dB at 121 */
}

const char *mixer_kind_name(mixer_kind_t kind)
{
    return kind == MIXER_WM8960 ? "WM8960" : kind == MIXER_TLV320 ? "TLV320AIC3204" : "other";
}

/* Set a raw control by MIXER-interface name (matches
 * `amixer cset iface=MIXER,name='NAME' value`). Handles INTEGER / BOOLEAN /
 * ENUMERATED element types, applied to every channel of the control. */
static int set_named_ctl(snd_ctl_t *ctl, const char *name, long value)
{
    snd_ctl_elem_id_t *id;
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_value_t *val;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&val);

    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, name);

    snd_ctl_elem_info_set_id(info, id);
    if (snd_ctl_elem_info(ctl, info) < 0) {
        log_warn("mixer: control '%s' not present", name);
        return -1;
    }

    snd_ctl_elem_value_set_id(val, id);
    unsigned int count = snd_ctl_elem_info_get_count(info);
    snd_ctl_elem_type_t type = snd_ctl_elem_info_get_type(info);

    for (unsigned int i = 0; i < count; i++) {
        switch (type) {
        case SND_CTL_ELEM_TYPE_INTEGER:
            snd_ctl_elem_value_set_integer(val, i, value);
            break;
        case SND_CTL_ELEM_TYPE_BOOLEAN:
            snd_ctl_elem_value_set_boolean(val, i, value ? 1 : 0);
            break;
        case SND_CTL_ELEM_TYPE_ENUMERATED:
            snd_ctl_elem_value_set_enumerated(val, i, (unsigned int)value);
            break;
        default:
            log_warn("mixer: control '%s' has unsupported type %d", name, type);
            return -1;
        }
    }
    if (snd_ctl_elem_write(ctl, val) < 0) {
        log_warn("mixer: failed to set '%s' = %ld", name, value);
        return -1;
    }
    log_debug("mixer: %s = %ld", name, value);
    return 0;
}

/* ---- TI TLV320AIC3204 ---- */

static int tlv_capture(snd_ctl_t *ctl, int pct)
{
    long v = tlv_capture_value(pct);
    int rc = set_named_ctl(ctl, "PGA Level Volume", v);
    if (rc == 0)
        log_info("mixer: input gain -> %d%% (%.1f dB, microphone amplifier %ld of 0..95)", pct, 0.5 * (double)v, v);
    return rc;
}

static int tlv_playback(snd_ctl_t *ctl, int pct)
{
    long v = tlv_playback_value(pct);
    int rc = set_named_ctl(ctl, "PCM Playback Volume", v);
    /* 0: a receiver, which never drives its transmit input */
    set_named_ctl(ctl, "LO DAC Playback Switch", pct > 0);
    if (rc == 0)
        log_info("mixer: output level -> %d%% (%.1f dB, DAC %ld of 0..175)%s", pct, 0.5 * (double)(v - 127), v,
                 pct > 0 ? "" : ", line-out off");
    return rc;
}

/* The routes of the hotspot HAT, and nothing else: radio audio on IN1_L to
 * the left ADC, the left DAC to line-out LOL. */
static void tlv_routes(snd_ctl_t *ctl, int line_gain_db)
{
    static const char *const off[] = {
        "IN1_L to Right Mixer Negative Resistor", "IN1_R to Left Mixer Positive Resistor",
        "IN1_R to Right Mixer Positive Resistor", "IN2_L to Left Mixer Positive Resistor",
        "IN2_L to Right Mixer Positive Resistor", "IN2_R to Left Mixer Negative Resistor",
        "IN2_R to Right Mixer Positive Resistor", "IN3_L to Left Mixer Positive Resistor",
        "IN3_L to Right Mixer Negative Resistor", "IN3_R to Left Mixer Negative Resistor",
        "IN3_R to Right Mixer Positive Resistor",
        "HPL Output Mixer IN1_L Switch", "HPL Output Mixer L_DAC Switch",
        "HPR Output Mixer IN1_R Switch", "HPR Output Mixer R_DAC Switch", "HP DAC Playback Switch",
        "LOR Output Mixer R_DAC Switch",
        "AGC Left Switch", "AGC Right Switch", "Auto-mute Switch",
    };
    for (size_t i = 0; i < sizeof off / sizeof off[0]; i++)
        set_named_ctl(ctl, off[i], 0);
    /* in: IN1_L against the common mode, through 10 kOhm (0 dB) */
    set_named_ctl(ctl, "IN1_L to Left Mixer Positive Resistor", 1);
    set_named_ctl(ctl, "CM_L to Left Mixer Negative Resistor",  1);
    set_named_ctl(ctl, "CM_R to Right Mixer Negative Resistor", 1);
    set_named_ctl(ctl, "Mic PGA Switch",            1);
    set_named_ctl(ctl, "ADCFGA Left Mute Switch",   0);
    set_named_ctl(ctl, "ADCFGA Right Mute Switch",  1);
    set_named_ctl(ctl, "ADC Level Volume",         24);     /* 0 dB: -12 dB + 0.5 dB a step */
    /* out: the left DAC on LOL, then the line driver ([audio] line_gain_db).
     * The converter cannot give more than 0 dB without clipping a full-scale
     * sample; more drive for a radio that needs it comes from here. */
    if (line_gain_db < -6) line_gain_db = -6;
    if (line_gain_db > 12) line_gain_db = 12;
    set_named_ctl(ctl, "LOL Output Mixer L_DAC Switch", 1);
    set_named_ctl(ctl, "LO Driver Gain Volume", 6 + line_gain_db);     /* -6 dB + 1 dB a step */
    if (line_gain_db != 0)
        log_info("mixer: line-out driver %+d dB ([audio] line_gain_db)", line_gain_db);
}

static snd_ctl_t *ctl_open(const char *card)
{
    snd_ctl_t *ctl = NULL;
    if (snd_ctl_open(&ctl, card, 0) < 0) {
        log_error("mixer: cannot open control for %s", card);
        return NULL;
    }
    return ctl;
}

/* One WM8960 volume, through the simple mixer (like `amixer set`). */
static int wm_volume(const char *card, const char *name, int pct, int playback)
{
    snd_mixer_t *mix = NULL;
    if (snd_mixer_open(&mix, 0) != 0 || !mix)
        return -1;
    int rc = -1;
    if (snd_mixer_attach(mix, card) == 0 &&
        snd_mixer_selem_register(mix, NULL, NULL) == 0 &&
        snd_mixer_load(mix) == 0)
        rc = set_simple_volume(mix, name, pct, playback);       /* 0 ok, -1 fail */
    else
        log_warn("mixer: simple mixer open failed on %s", card);
    snd_mixer_close(mix);
    return rc;
}

int mixer_apply_raw_audio(const char *card, mixer_kind_t kind, int playback_pct, int capture_pct,
                          int line_gain_db)
{
    if (kind == MIXER_OTHER)
        return -1;
    snd_ctl_t *ctl = ctl_open(card);
    if (!ctl)
        return -1;
    if (kind == MIXER_TLV320) {
        tlv_routes(ctl, line_gain_db);
        if (playback_pct >= 0) tlv_playback(ctl, playback_pct);
        if (capture_pct >= 0)  tlv_capture(ctl, capture_pct);
        snd_ctl_close(ctl);
        log_info("mixer: TLV320AIC3204 set on %s — in on IN1_L, out on LOL, the rest off", card);
        return 0;
    }

    /* --- volumes via the simple mixer (like `amixer set`) --- */
    if (playback_pct >= 0)
        wm_volume(card, "Headphone", playback_pct, 1);      /* DAC -> radio */
    if (capture_pct >= 0)
        wm_volume(card, "Capture", capture_pct, 0);         /* radio -> ADC */

    /* Disable ALC and de-emphasis; flatten the path (from hotspot_volume). */
    set_named_ctl(ctl, "DAC Deemphasis Switch", 0);
    set_named_ctl(ctl, "ALC Function",          0);
    set_named_ctl(ctl, "ALC Target",            0);
    set_named_ctl(ctl, "ALC Mode",              1);
    set_named_ctl(ctl, "ALC Attack",            0);
    set_named_ctl(ctl, "ALC Decay",             0);
    set_named_ctl(ctl, "ALC Hold Time",         0);
    set_named_ctl(ctl, "ALC Max Gain",          0);
    set_named_ctl(ctl, "ALC Min Gain",          0);
    set_named_ctl(ctl, "ADC High Pass Filter Switch", 0);

    snd_ctl_close(ctl);
    log_info("mixer: raw-audio profile applied on %s", card);
    return 0;
}

int mixer_set_capture(const char *card, mixer_kind_t kind, int capture_pct)
{
    if (kind == MIXER_WM8960)
        return wm_volume(card, "Capture", capture_pct, 0);
    if (kind != MIXER_TLV320)
        return -1;
    snd_ctl_t *ctl = ctl_open(card);
    if (!ctl)
        return -1;
    int rc = tlv_capture(ctl, capture_pct);
    snd_ctl_close(ctl);
    return rc;
}

int mixer_set_playback(const char *card, mixer_kind_t kind, int playback_pct)
{
    if (kind == MIXER_WM8960)
        return wm_volume(card, "Headphone", playback_pct, 1);
    if (kind != MIXER_TLV320)
        return -1;
    snd_ctl_t *ctl = ctl_open(card);
    if (!ctl)
        return -1;
    int rc = tlv_playback(ctl, playback_pct);
    snd_ctl_close(ctl);
    return rc;
}

void mixer_card_from_device(const char *dev, char *out, size_t cap)
{
    const char *colon = dev ? strchr(dev, ':') : NULL;   /* "plughw:0" -> "hw:0" */
    if (colon)
        snprintf(out, cap, "hw:%s", colon + 1);
    else
        snprintf(out, cap, "hw:0");
}

mixer_kind_t mixer_card_kind(const char *card, char *name_out, size_t cap)
{
    snd_ctl_t *ctl = NULL;
    snd_ctl_card_info_t *info;
    snd_ctl_card_info_alloca(&info);
    if (name_out && cap) snprintf(name_out, cap, "?");
    if (snd_ctl_open(&ctl, card, 0) < 0)
        return MIXER_OTHER;
    mixer_kind_t kind = MIXER_OTHER;
    if (snd_ctl_card_info(ctl, info) == 0) {
        const char *n[] = { snd_ctl_card_info_get_name(info), snd_ctl_card_info_get_driver(info),
                            snd_ctl_card_info_get_mixername(info), snd_ctl_card_info_get_longname(info) };
        if (name_out && cap) snprintf(name_out, cap, "%s", n[0] ? n[0] : "?");
        for (int i = 0; i < 4 && kind == MIXER_OTHER; i++) {
            if (!n[i])
                continue;
            if (strcasestr(n[i], "wm8960"))
                kind = MIXER_WM8960;
            else if (strcasestr(n[i], "audiosense") || strcasestr(n[i], "tlv320") || strcasestr(n[i], "aic32"))
                kind = MIXER_TLV320;
        }
    }
    snd_ctl_close(ctl);
    return kind;
}
