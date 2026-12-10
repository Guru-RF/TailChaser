/* SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS */
/* TailChaser — the box itself, for the admin pages: the root helper
 * (Tailscale, SSH keys, the setup, a reboot) and what the setup pages ask.
 *
 * The programs run as the user "tailchaser". What needs root goes through
 * one helper, tools/tailchaser-helper, which sudo lets that user run and
 * which checks every argument itself. Where the helper is not installed (a
 * node set up by hand with bootstrap.sh) the admin pages simply do not show
 * these parts.
 */
#ifndef TAILCHASER_SYSTEM_H
#define TAILCHASER_SYSTEM_H

#include <stdbool.h>
#include <stddef.h>

#define SYS_HELPER   "/usr/local/lib/tailchaser/tailchaser-helper"
#define SYS_SUDOERS  "/etc/sudoers.d/tailchaser"

/* The helper is installed and this user may run it. */
bool sys_available(void);

/* Runs the helper with these arguments (NULL at the end) and `in` on its
 * standard input. What it printed is in *out (malloc'd, a string; standard
 * output and error together). Returns its exit status, -1 when it could not
 * be started. It blocks for as long as the helper takes: joining a tailnet
 * can be half a minute. */
int sys_helper(const char *const *args, const char *in, size_t in_len, char **out);

/* ---- the setup pages ---- */

typedef struct {
    const char *section, *key;      /* the setting: [section] key                  */
    const char *label, *hint;
    bool        required;
    bool        secret;             /* a password box; never sent back to the page */
    const char *choices;            /* "a|b": one of these, or NULL                */
} setup_field_t;

typedef struct {
    const char *role, *title, *what;
    bool        sound;              /* it has a radio on a sound card */
    setup_field_t fields[12];       /* ends at section == NULL         */
} setup_role_t;

const setup_role_t *setup_role(const char *name);
/* {"roles":[...]} for the page. has_conf(role, ctx): a configuration of that
 * role is on the box already. */
char *setup_json(bool (*has_conf)(const char *role, void *ctx), void *ctx, const char *failed);

/* A value that can stand in a configuration file on one line. */
bool setup_value_ok(const char *v);
/* `text` with [section] key set to value: the line that has the key, also
 * when it is commented out, is replaced; otherwise one is added. malloc'd. */
char *setup_conf_set(const char *text, const char *section, const char *key, const char *value);

/* The setup program: tailchaser-setup. */
int tailchaser_setup_main(int argc, char **argv);

#endif /* TAILCHASER_SYSTEM_H */
