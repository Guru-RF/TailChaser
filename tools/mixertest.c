/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* mixertest — what TailChaser does to the sound card's mixer at start, by hand.
 *
 *   mixertest hw:0                which codec is it, and what are the scales
 *   mixertest hw:0 77 50          set it: playback_pct 77, capture_pct 50
 *   mixertest hw:0 keep 50        ...only the input gain
 *
 * Setting changes the sound card as a starting TailChaser would: on a node
 * that is running, the levels change under it. Nothing is keyed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "mixer.h"

static int pct_arg(const char *s)
{
    if (!strcmp(s, "keep"))
        return -1;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (!end || *end || v < 0 || v > 100) {
        fprintf(stderr, "mixertest: %s is not 0..100 or keep\n", s);
        exit(2);
    }
    return (int)v;
}

int main(int argc, char **argv)
{
    if (argc != 2 && argc != 4) {
        fprintf(stderr, "usage: mixertest hw:N [playback_pct capture_pct]   (0..100, or keep)\n");
        return 2;
    }
    char name[80];
    mixer_kind_t kind = mixer_card_kind(argv[1], name, sizeof name);
    printf("%s: \"%s\" — %s\n", argv[1], name,
           kind == MIXER_OTHER ? "not a codec TailChaser sets: its mixer is left alone" : mixer_kind_name(kind));
    if (kind == MIXER_OTHER)
        return 1;
    printf("capture_pct   0 = %+.2f dB, 50 = %+.2f dB, 100 = %+.2f dB\n", (double)mixer_capture_db(kind, 0),
           (double)mixer_capture_db(kind, 50), (double)mixer_capture_db(kind, 100));
    printf("playback_pct  0 = %+.1f dB, 77 = %+.1f dB, 100 = %+.1f dB\n", (double)mixer_playback_db(kind, 0),
           (double)mixer_playback_db(kind, 77), (double)mixer_playback_db(kind, 100));
    if (argc == 4) {
        log_set_level(LOG_DEBUG);
        return mixer_apply_raw_audio(argv[1], kind, pct_arg(argv[2]), pct_arg(argv[3]), 0) == 0 ? 0 : 1;
    }
    return 0;
}
