/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — the admin portal and the remote API.
 *
 *   /admin              a page: log in, edit the configuration, restart the
 *                       node, block the receiver or the transmitter, make API
 *                       keys. One user, "admin"; the password is "admin" until
 *                       the first login, which has to change it.
 *   /admin/api/...      what that page talks to (session cookie)
 *                       On a box with the root helper (system.h) also:
 *                       Tailscale, SSH keys, a reboot, the setup again.
 *   /api/v1/status      the status, for other programs        (API key)
 *   /api/v1/block       GET: what is blocked; POST rx=0|1 tx=0|1 (control key)
 *
 * What is kept — the password (PBKDF2), the keys (SHA-256, never the key
 * itself) and the two blocks — is in one small file in the state directory,
 * so a block set from far away is still there after a restart.
 *
 *                       And the levels: measure the input level, set the
 *                       output level, a test transmission.
 *
 * Everything here runs on the status server's thread; the main loop only
 * reads the two blocks and the restart request (atomics), and takes what was
 * asked about the levels (admin_levels_cmd): the sound card and the engine
 * are the main loop's.
 */
#ifndef TAILCHASER_ADMIN_H
#define TAILCHASER_ADMIN_H

#include <stdbool.h>
#include <stddef.h>

typedef struct admin admin_t;

typedef struct {
    const char *method, *path, *query;      /* query: after the '?', or "" */
    const char *cookie, *authorization, *api_key, *marker;  /* headers, or "" */
    const char *body;
    size_t      body_len;
    const char *peer;                       /* dotted address of the client */
} http_req_t;

typedef struct {
    const char *status;                     /* "200 OK" */
    const char *type;
    const char *body;                       /* static, or `buf` */
    size_t      len;
    char        header[256];                /* extra header lines, each with \r\n */
    char       *buf;                        /* malloc'd; the server frees it */
} http_resp_t;

/* state_file: where password, keys and blocks are kept. conf_path: the
 * configuration this program was started with. exe: the program itself, to
 * check a new configuration with (-t). */
admin_t *admin_new(const char *state_file, const char *conf_path, const char *role, const char *exe);
void     admin_free(admin_t *a);
/* The setup program (tailchaser-setup): there is no role and no configuration
 * yet; the portal asks which of the five programs this box is to be.
 * confdir: where <role>.conf and <role>.conf.example are. bindir: where the
 * five programs are. */
void     admin_set_setup(admin_t *a, const char *confdir, const char *bindir);

/* True when the request was for the portal or the API; `out` is filled in.
 * status_json builds what /status.json shows into a malloc'd string. */
bool admin_handle(admin_t *a, const http_req_t *in, http_resp_t *out,
                  char *(*status_json)(void *ctx, size_t *len), void *ctx);

/* For the main loop. */
void admin_blocks(const admin_t *a, bool *rx, bool *tx);
bool admin_restart_wanted(const admin_t *a);

/* ---- the levels ---- */
#include "level.h"

/* What the page shows: the main loop fills it in and keeps it up to date. */
typedef struct {
    bool  measure;          /* there is a receiver on a sound card to measure      */
    bool  tx;               /* there is a transmitter                              */
    bool  settable;         /* the sound card is one TailChaser sets (mixer.h)     */
    char  card[48];         /* "WM8960", "TLV320AIC3204", "other", "a file"        */
    int   capture_pct, playback_pct;    /* [audio]; -1 = keep                      */
    float capture_db, playback_db;      /* ...what that is in dB                   */
    float tx_level_db;                  /* [tx] level_db                           */
    level_report_t m;       /* the measurement: where it is, or what came out      */
    int   from_pct, to_pct; /* ...and what was done with it; to_pct -1 = nothing   */
    float applied_db;
    bool  saved;
    char  note[720];        /* in plain words                                      */
} admin_levels_t;

/* What was asked for on the page since the last call. */
typedef struct {
    bool  measure;   int seconds;
    bool  cancel;
    bool  set_level; float tx_level_db;
    bool  set_play;  int playback_pct;
    bool  test;
} admin_levels_cmd_t;

void admin_levels_put(admin_t *a, const admin_levels_t *lv);
bool admin_levels_cmd(admin_t *a, admin_levels_cmd_t *out);
/* Write [section] key = value into the configuration file, in place: a level
 * that was set on the page is still there after a restart. */
bool admin_conf_set(admin_t *a, const char *section, const char *key, const char *value);

#endif /* TAILCHASER_ADMIN_H */
