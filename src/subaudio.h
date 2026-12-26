/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — a short data frame under the voice: docs/SUBAUDIO.md.
 *
 * While the transmitter is keyed, a narrow data signal says who this node is,
 * that it is on SvxLink, which talkgroup, who is talking, and whether the
 * station on its input clips, is off frequency or too wide. It sits in the
 * gap between the highest CTCSS tone (254.1 Hz) and the voice (from 300 Hz):
 * 31.25 symbols a second of pi/4-DQPSK on 280 Hz, 260.5 to 299.5 Hz. It is no
 * tone: the bits are scrambled and the carrier is suppressed.
 *
 * The format is SmartSPOT's (Guru-RF), and this code is the transmitter of
 * that project, brought over. TailChaser uses the four bits of the header
 * that SmartSPOT sends as 0: the flags below.
 *
 *   subaudio_frame()    what is known, as the symbols of one frame
 *   subaudio_enc_t      those symbols as audio, added to what goes to the
 *                       transmitter (audio.c): one frame 300 ms after the key,
 *                       the next a second after each one ends
 *   subaudio_clear_t    a high-pass for the voice, before the limiter
 *                       (engine.c), so that nothing of it is where the data is
 *
 * A user's radio can send a frame of its own under its voice, on a node's
 * input: its callsign, what radio it is, its firmware and its power
 * (docs/SUBAUDIO-INPUT.md). That is a frame of version 1. A second kind of
 * such a frame says where the station is, when its operator switched that on.
 *
 *   subaudio_station_t  what such a frame says
 *   subaudio_dec_t      the receiver: the audio of a node's own receiver in,
 *                       frames out (engine.c, [subaudio] input)
 */
#ifndef TAILCHASER_SUBAUDIO_H
#define TAILCHASER_SUBAUDIO_H

#include <stdbool.h>
#include <stdint.h>

/* ---- the signal ---- */
#define SUBAUDIO_CARRIER_HZ 280.0
#define SUBAUDIO_BAUD       31.25       /* 125 / 4: a whole number of samples at 8, 16, 32 and 48 kHz */
#define SUBAUDIO_ROLLOFF    0.25        /* root raised cosine */
#define SUBAUDIO_SPAN       12          /* symbols of the pulse that are made */

/* ---- the frame ---- */
#define SUBAUDIO_RUNIN      4           /* symbols before the sync word */
#define SUBAUDIO_SYNC_SYMS  16
#define SUBAUDIO_SYNC       0x7C5BC622u /* its 32 bits, the first one on the air at the top */
#define SUBAUDIO_CALL       9           /* characters of a callsign */
#define SUBAUDIO_WORDS_MAX  12          /* Golay words of the body: everything there is */
#define SUBAUDIO_SYMS_MAX   (SUBAUDIO_RUNIN + SUBAUDIO_SYNC_SYMS + 12 * (1 + SUBAUDIO_WORDS_MAX))
#define SUBAUDIO_VERSION    0           /* a node's frame: docs/SUBAUDIO.md */
#define SUBAUDIO_VERSION_1  1           /* the header says a kind and a length: docs/SUBAUDIO-INPUT.md */
#define SUBAUDIO_KIND_STATION 0         /* version 1: a user's radio about itself */
#define SUBAUDIO_KIND_POSITION 1        /* version 1: where that radio is */

/* When, within a transmission. Not part of the format. */
#define SUBAUDIO_LEAD_MS    300         /* from the key to the first frame */
#define SUBAUDIO_GAP_MS     1000        /* from the end of a frame to the next one */

typedef enum {
    SUBAUDIO_IDLE = 0, SUBAUDIO_SVXLINK, SUBAUDIO_DSTAR, SUBAUDIO_DMR, SUBAUDIO_YSF, SUBAUDIO_ECHOLINK,
    SUBAUDIO_ALLSTAR, SUBAUDIO_OTHER
} subaudio_mode_t;

/* The last four bits of the header (docs/SUBAUDIO.md "Header"). The first
 * three are about the station on this node's own input. */
#define SUBAUDIO_F_CLIP     0x8         /* its audio clipped at this receiver's input        */
#define SUBAUDIO_F_OFFFREQ  0x4         /* it is off frequency                               */
#define SUBAUDIO_F_WIDE     0x2         /* its deviation is too wide                         */
#define SUBAUDIO_F_REPEATER 0x1         /* this transmitter repeats its own input             */

/* What a frame says. */
typedef struct {
    char     call[SUBAUDIO_CALL + 1];   /* this node's own callsign */
    uint8_t  mode;                      /* subaudio_mode_t */
    bool     has_tg;
    uint32_t tg;                        /* below 2^24 */
    bool     has_report;
    uint8_t  report;                    /* subaudio_report() */
    char     remote[SUBAUDIO_CALL + 1]; /* the station that is heard; "": not known */
    uint8_t  flags;                     /* SUBAUDIO_F_* */
} subaudio_info_t;

/* A callsign as 48 bits: nine characters to the base of 40, the first one
 * counts most. Small letters are taken for capitals, what is not in the
 * alphabet for '?', what is longer is cut. And back. */
uint64_t subaudio_call_pack(const char *call);
void     subaudio_call_unpack(uint64_t v, char out[SUBAUDIO_CALL + 1]);

/* A signal report: s 0..9 for S0..S9 and 10..15 for S9+10..S9+60 dB; r the
 * readability 1..5, or 0. */
uint8_t  subaudio_report(int s, int r);

/* 12 bits as the 24 of the extended Golay code: the word, 11 check bits, one parity bit. */
uint32_t subaudio_golay(unsigned word);

/* The same things as the numbers that go into a frame: what crosses from the
 * main thread to the audio thread. */
typedef struct {
    uint64_t call, remote;              /* 48 bits each */
    uint32_t tg;
    uint8_t  mode, report, flags;
    bool     has_tg, has_report, has_remote;
    /* a station's frame (version 1) in place of a node's: subaudio_station_wire() */
    bool     station, st_radio;
    uint8_t  st_power, st_type, st_more;    /* st_more: bytes after the firmware, 0, 3 or 6 */
    uint16_t st_fw;
    uint8_t  st_extra[6];
    /* ...or its position (kind 1): subaudio_position_wire() */
    bool     position;
    int32_t  pos_lat, pos_lon;              /* 24 bits each, signed */
    uint8_t  pos_more;                      /* the byte after them */
} subaudio_wire_t;

void subaudio_wire(const subaudio_info_t *in, subaudio_wire_t *out);

/* ---- a station's frame (docs/SUBAUDIO-INPUT.md) ---- */

/* The radio types that have a number: a radio with the firmware that sends
 * the frame. 240 to 255 are for experiments. The numbers are provisional
 * (docs/SUBAUDIO-INPUT.md). */
#define SUBAUDIO_TYPE_NONE       0
#define SUBAUDIO_TYPE_PORTARF    1
#define SUBAUDIO_TYPE_SMARTSPOT  2
#define SUBAUDIO_TYPE_RT950PRO_FERRITE 3    /* Radtel RT-950 Pro running Ferrite */
#define SUBAUDIO_TYPE_EXPERIMENT 240

typedef struct {
    char     call[SUBAUDIO_CALL + 1];
    uint32_t power_mw;                  /* the transmitter's power in milliwatts; 0: not said */
    bool     has_radio;                 /* the type and the firmware are in the frame */
    uint8_t  type;                      /* SUBAUDIO_TYPE_*; 0: not said */
    uint8_t  fw_major, fw_minor, fw_patch;  /* up to 31.31.63; 0.0.0: not said */
    uint8_t  more;                      /* bytes after these that this code does not know: 0, 3 or 6 */
    uint8_t  extra[6];
    /* where it is: a frame of its own (kind 1), which says the callsign and this */
    bool     has_pos;
    double   lat, lon;                  /* degrees, north and east positive */
    uint8_t  ambiguity;                 /* 0: as exact as the radio has it; 1..4: SUBAUDIO_AMBIGUITY */
    int64_t  pos_heard;                 /* wall clock when it was heard; not in the frame */
} subaudio_station_t;

/* What the operator took off the position before it was sent, as APRS has
 * it: 1 = to a tenth of a minute, 2 = a minute, 3 = ten minutes, 4 = a
 * degree. How many decimals of a degree are then still worth showing. */
#define SUBAUDIO_AMBIGUITY_MAX 4
int      subaudio_position_decimals(unsigned ambiguity);
/* Degrees as the 24 bits of the frame and back: `half` is 90 for a latitude
 * and 180 for a longitude. */
int32_t  subaudio_degrees_pack(double deg, double half);
double   subaudio_degrees_unpack(int32_t v, double half);
/* "51.21944 N, 2.89722 E" */
void     subaudio_position_text(const subaudio_station_t *s, char *out, int room);
/* The position frame of a station that has_pos. */
void     subaudio_position_wire(const subaudio_station_t *in, subaudio_wire_t *out);

/* The power as one byte, m * 10^(e-2) W with m 1..63 in the low six bits and
 * e 0..3 in the top two: 10 mW to 630 W. 0: not said. And back. */
uint8_t  subaudio_power_pack(uint32_t mw);
uint32_t subaudio_power_unpack(uint8_t b);
/* The name of a type; NULL for a number that has none. */
const char *subaudio_type_name(unsigned type);
/* "PortaRF, firmware 1.2.3, 5 W": what there is; "" when the frame says only the callsign. */
void     subaudio_station_text(const subaudio_station_t *s, char *out, int room);
/* "1.2.3", or "" when it is not said. */
void     subaudio_station_fw(const subaudio_station_t *s, char out[12]);
/* "5", "0.5", "0.01": the power in watts; "" when it is not said. */
void     subaudio_station_watts(const subaudio_station_t *s, char out[12]);
void     subaudio_station_wire(const subaudio_station_t *in, subaudio_wire_t *out);
/* The same as one line of text, for the link from a receiver to its repeater
 * (nettrx.c, netrx.c): "tailchaser:station call=ON4XXX mw=5000 type=1 fw=1.2.3
 * frames=2 level=-30.0 lat=51.21944 lon=2.89722". Without type= the frame had
 * no type and no firmware; without lat= and lon= no position was heard.
 * And back; false: not such a line. What comes over the link is not trusted:
 * the callsign is brought to the alphabet, the numbers to their range. */
#define SUBAUDIO_LINE "tailchaser:station "
void     subaudio_station_line(const subaudio_station_t *s, int frames, float level_db, char *out, int room);
bool     subaudio_station_parse(const char *line, subaudio_station_t *s, int *frames, float *level_db);

/* One frame, as what each symbol turns the carrier by: 0..3 for the bit pairs
 * 00, 01, 10, 11. Returns how many symbols, at most SUBAUDIO_SYMS_MAX. */
int subaudio_frame(const subaudio_wire_t *w, uint8_t dibit[SUBAUDIO_SYMS_MAX]);

/* ---- the frame as audio ---- */
typedef struct {
    int     rate, sps;                  /* samples in a symbol */
    float  *pulse;                      /* SUBAUDIO_SPAN * sps + 1 of them */
    double  most;                       /* the peak of the pulses, for an amplitude of 1 */
    double  amp;                        /* of the carrier's two halves: the RMS times the root of two */
    double  peak;                       /* what it never goes beyond, in samples */
    uint8_t phase[SUBAUDIO_SYMS_MAX];   /* of each symbol, in eighths of a turn */
    int     nsym;                       /* 0: no frame is on its way */
    long    pos, wait;                  /* where in the frame; samples until the next one starts */
    double  turn, step;                 /* the carrier, radians */
    unsigned frames;                    /* begun since the init */
} subaudio_enc_t;

/* level_db: the RMS of the data, dBFS. false: no memory, or a rate in which a
 * symbol is no whole number of samples (44.1 kHz). */
bool   subaudio_enc_init(subaudio_enc_t *e, int rate, float level_db);
void   subaudio_enc_free(subaudio_enc_t *e);
/* Another level, from the next sample on. */
void   subaudio_enc_level(subaudio_enc_t *e, float level_db);
/* The peak a level gives, as a fraction of full scale: what the limiter has
 * to leave free for it. */
double subaudio_peak(int rate, float level_db);
/* Nothing is transmitted: a frame on its way is dropped, and the next
 * transmission begins with its lead. */
void   subaudio_enc_off(subaudio_enc_t *e);
/* n samples of a transmission, every `stride`-th of pcm: the frame on its way
 * is added, and when it is time for the next one, it is made from `now`
 * (NULL: none is begun). What does not fit in 16 bits is cut; returns how
 * many samples were. */
int    subaudio_enc_add(subaudio_enc_t *e, int16_t *pcm, int n, int stride, const subaudio_wire_t *now);

/* ---- the voice, kept out of where the data is ----
 * A tenth-order inverse Chebyshev high-pass: 40 dB down at 300 Hz and below,
 * 3 dB down at 343 Hz. It comes before the limiter. */
#define SUBAUDIO_CLEAR_SECTIONS 5
typedef struct { double b0, b1, a1, a2, z1, z2; } subaudio_sec_t;       /* b2 is b0 */
typedef struct { subaudio_sec_t sec[SUBAUDIO_CLEAR_SECTIONS]; } subaudio_clear_t;

void subaudio_clear_init(subaudio_clear_t *c, int rate);
void subaudio_clear_reset(subaudio_clear_t *c);
void subaudio_clear_run(subaudio_clear_t *c, int16_t *pcm, int n, int stride);

/* ---- the receiver ----
 * The audio of a receiver in, as it comes from the sound card; frames out. It
 * brings the 280 Hz down to 0, keeps 16 values a symbol, filters them with the
 * transmitter's pulse and looks for the sync word at every one of them. */
typedef struct {
    bool     station;                   /* version 1, from a station: `st`. Else a node's frame: `node` */
    int      kind;                      /* of a station's frame: SUBAUDIO_KIND_*. A position says only the
                                         * callsign and where */
    subaudio_info_t    node;
    subaudio_station_t st;
    int      mended;                    /* bits the code put right */
    float    level_db;                  /* the RMS of the data as it was received, dBFS */
    float    sync;                      /* how well the sync word fitted, 0..1 */
} subaudio_heard_t;

typedef struct subaudio_dec subaudio_dec_t;

/* NULL: no memory, or a rate in which a symbol is no 16 whole steps (44.1 kHz). */
subaudio_dec_t *subaudio_dec_new(int rate);
void subaudio_dec_free(subaudio_dec_t *d);
/* What was heard so far is forgotten (the receiver was deaf for a while). */
void subaudio_dec_reset(subaudio_dec_t *d);
/* n samples more. true: a frame ended in them and is in *out (at most one a
 * call: give it no more than a second at a time). */
bool subaudio_dec_run(subaudio_dec_t *d, const int16_t *pcm, int n, subaudio_heard_t *out);

#endif /* TAILCHASER_SUBAUDIO_H */
