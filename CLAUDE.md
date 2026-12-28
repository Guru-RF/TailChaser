# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

TailChaser is FM repeater and simplex-node software in C11 for a Raspberry Pi
with a sound card and a radio, on an SvxReflector talkgroup. It speaks
SvxLink's protocols (SvxReflector v3 with TLS and certificates, v2 with a
password; RemoteTrx on TCP 5210) and contains no SvxLink code. README.md is the
user manual, and its "Layout" section maps the source files. The other docs:
`docs/DETECTION.md` (how the gate decides), `docs/API.md` (the HTTP API),
`docs/SUBAUDIO.md` (the data frame under the voice, `[subaudio]`),
`docs/SUBAUDIO-INPUT.md` (the frame a user's radio sends under its own voice)
`docs/SUBAUDIO-INPUT-IMPLEMENTATION.md` (how the node reads it) and
`docs/SUBAUDIO-INPUT-RT950.md` (sending it from a Radtel RT-950 Pro on Ferrite).
`[advice]` (README "Advice to a station on the input", `src/advice.c`) tells
a station that clips, is too low or too wide: the receiver that heard the over
measures (an SDR: deviation or waterfall width, in `sdr.c`), the node that
transmits judges and speaks.

## Build and test

```sh
make NOGPIO=1                     # a desktop without libgpiod: all five programs, and tailchaser-setup
make NOGPIO=1 tailchaser-duplex   # one program
make NOGPIO=1 check               # the whole hardware-free suite, ~3 min (python3 and the openssl command)
make NOGPIO=1 debug               # ASan/UBSan, -Og -g (cleans first)
make NOGPIO=1 tools               # vadtest, gatetest, dtmftest, agctest, ...: one detector on WAV files
```

- **Pass `NOGPIO=1` on every make call on a machine without libgpiod**, single
  targets too. `pkg-config` is asked for all the packages at once, so without
  `NOGPIO=1` the Opus, ALSA and OpenSSL flags are missing as well. On the Pi,
  plain `make` picks `src/gpio.c` (libgpiod 2) or `src/gpio_v1.c` (1.x).
- There is no separate linter. The build uses
  `-Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes`; keep it free of warnings.
- **One suite:** build what it needs, then run it with the arguments the
  `check` target in the Makefile gives it, e.g.
  `python3 tests/monitor.py ./tailchaser-duplex`. Suites print `ok` / `FAIL`
  lines and exit non-zero when a check fails.
- `make interop REFLECTOR_IMAGE=<image>` (two nodes through a real svxreflector),
  `make cutover` (bootstrap.sh replace-svxlink / rollback under systemd) and
  `make systemtest` (the image's first setup under systemd: the real units,
  sudo and the helper as root) need Docker and are not part of `check`.
- `sudo image/build.sh` builds the SD card image. It needs root, loop devices
  and, on a machine that is not arm64, qemu-user-static.

## How the tests work

The tests use no hardware and no outside network: the real programs run
against stand-ins.

- **The sound card:** `[audio] alsa_device = file:pause:2000,a.wav,b.wav`
  switches a program to bench mode, with no radio, GPIO or sound card. Each
  WAV (16 kHz, 16-bit) is played as one squelch opening and `pause:MS` is
  silence, in real time, after a 1 s lead-in. `[audio] tx_record = out.wav`
  records what would be transmitted, in stereo: the audio on the left, PTT on
  the right.
- **The shared harness** is in `tests/e2e_simplex.py`, and the other suites
  import it:
  - `Reflector`: an SvxReflector stand-in, with its encrypted audio in pure
    Python and its certificates made with `openssl`.
  - `Sa818`: a pty, which the program finds through `TAILCHASER_BENCH_RADIO`.
  - `Node`: runs a program on a config and reads `status.json`.
  - `Recording`: reads a `tx_record` file.
  - `Checks`: collects the `ok` / `FAIL` lines.
- **The root helper** (`tools/tailchaser-helper`) runs in `tests/setup.py`
  as an ordinary user: with `TAILCHASER_HELPER_TEST_ROOT=DIR` every path is
  under DIR and `systemctl`, `tailscale`, ... are the stand-ins in `DIR/bin`.
  The helper looks at that variable only when it is not root. The programs
  find the helper through `TAILCHASER_HELPER` (no sudo then).
- `TAILCHASER_FAKE_EPOCH` sets the wall clock, for the Morse identification and
  the announcements on the hour.
- **Log lines are an interface:** the tests read them (`Node.logtext()`), and
  `bootstrap.sh` waits for `reflector: logged in as`. Grep tests/ and
  bootstrap.sh before you reword a log message.
- The tests use the Python standard library only. numpy appears only in
  `tests/make_corpus.py`, which is not part of `check`.

## Architecture

- **Five programs, one set of objects.** Each `src/bin/<role>.c` is a one-line
  `main()`. `src/role.c` gives each program its flags (`rx`, `tx`, `reflector`,
  `uplink`, `remote_rx`, `repeater`, `sdr`). `main.c` and `engine.c` set up and
  do only what those flags allow. For example, "repeaters" means
  `role->repeater`: duplex and transmitter.
- **One thread runs the node.** `main.c` sets everything up, then runs a
  `poll()` loop. That loop is the only caller of `engine_*`. Every other part
  runs on a thread of its own and hands its data over through fds and queues:
  - the sound card (`audio.c`: ALSA, the file stand-in, or an SDR);
  - the reflector (`reflector.c`, a TCP/TLS thread and a UDP thread);
  - the SA818 (`serial_worker.c`);
  - the web SDR (`sdr.c`);
  - the HTTP server (`status.c`, `admin.c`);
  - the listen-in websockets (`monitor.c`; the engine feeds them under a mutex).
- **The sound card is the clock.** `engine_on_frame()` is called once per
  20 ms frame (320 samples). The audio is 16 kHz mono 16-bit, fixed: it is the
  SvxLink network rate. Every engine timer counts frames: the TX delay, the
  hang time, the time-out, the Morse and the beeps. When frames stop
  (`AUDIO_STALL_MS`) or the PTT line fails, `main.c` exits and systemd
  restarts the program.
- **`engine.c`** is the node logic for all roles:
  - the transmitter, `TX_OFF → TX_DELAY → TX_ON → TX_TAIL`, through `key()` and `unkey()`;
  - overs from the local receiver (`rx_over_*`, after the gate);
  - overs from the talkgroup (`net_over_*`: Opus decoded, then levelled);
  - `feed()`, which fills the sound card's transmit queue;
  - roger beeps, the Morse identification and the announcements;
  - the voter (`vote_*`), for receivers elsewhere. `netrx.c` is the link to a
    `tailchaser-receiver` or `-sdrreceiver`, and `nettrx.c` is that program's
    side of it.
- **The gate** (`gate.c`, `vad.c`, `dtmf.c`, explained in `docs/DETECTION.md`)
  decides for each over whether there is a voice on it. Only then does the over
  go to the talkgroup, from a look-back buffer so that the first word is kept.
- **The reflector client** is split up as follows:
  - `reflector.c`: the session and its threads;
  - `refmsg.c`: the messages;
  - `refcrypto.c`: the encrypted audio;
  - `tls.c`: the TLS connection;
  - `pki.c`: the key, the certificate request and the renewal;
  - `srv.c`: the DNS SRV lookup.
- **The TI TLV320AIC3204 module** gets TailChaser's own overlay,
  `system/overlays/tailchaser-audiosense.dts` (`make install-overlay`, needs
  `dtc`), with `gpio=26=op,dh` in `config.txt`: the kernel's `audiosense-pi`
  holds the codec in reset on kernel 6.18. Only new installs and the setup
  pages write it; a box with `dtoverlay=audiosense-pi` keeps that line.
- **The sound card's mixer** (`mixer.c`) is set at every start for the two
  codecs TailChaser knows: the WM8960 and the TI TLV320AIC3204 (routes and
  levels; `tools/mixertest.c` does the same by hand). Another card is left
  alone.
- **The levels in the admin portal** (`level.c`, `levels_*` in `main.c`): the
  page only asks (`admin_levels_cmd`). The engine measures the input level on
  the frames as they come (`engine_level_*`), with receiver and transmitter
  held; the main loop turns the result into `[audio] capture_pct`, sets the
  mixer and writes the configuration (`admin_conf_set`). `tests/levels.py`.
- `sdr.c` `#include`s `sdr_kiwi.inc`, `sdr_uber.inc` and `sdr_local.inc`
  (RTL-SDR, HydraSDR); they are not compiled on their own. The Makefile turns
  `src/admin.html` into `src/admin_page.h`; edit the HTML, not the header.

- **The box itself** (the ready-made image, or `make install-system`):
  - `tailchaser-setup` (`src/bin/setup.c`, `tailchaser_setup_main()` in
    `src/system.c`) is a sixth program from the same objects. It serves only
    the admin portal, in setup mode (`admin_set_setup()`), on a box that runs
    none of the five. It opens no sound card, GPIO line or radio.
  - `src/system.c` also holds what the setup asks per role (`SETUP[]`), the
    function that fills an answer into a `config/<role>.conf.example`
    (`setup_conf_set()`), and `sys_helper()`: the admin portal's call to
    `sudo -n tailchaser-helper`.
  - `tools/tailchaser-helper` (Python, standard library) is everything that
    is done as root: Tailscale, the SSH keys of the login user, writing the
    configuration and switching units at a setup, a reboot. What takes long
    (the wait for a Tailscale login in a browser) it starts as a unit of its
    own and returns: the admin portal's one HTTP thread only asks for the state. `system/sudoers`
    allows the user `tailchaser` that one file. It does its work in a unit of
    its own (`systemd-run`), because the caller's unit has `ProtectSystem`
    and `ProtectHome`.
  - `systemd/tailchaser-setup.service` has `Conflicts=` and `Before=` on the
    five units: they share port 8080. `tailchaser-setup-check.service` puts
    the setup pages back when the program chosen there does not stay up.
  - `image/build.sh` and `image/customize.sh` make the SD card image from
    Raspberry Pi OS Lite.

## What must stay true

- **The transmitter cannot get stuck.** The PTT line is taken and pinned
  inactive before anything else is set up. `[tx] timeout_s` limits every
  transmission. Whatever ends the program, the systemd unit then runs
  `tailchaser-<role> -u` (`ExecStopPost`), which releases PTT and the PA line.
- **A box that was not set up does not transmit.** A config whose REQUIRED
  lines are still commented out makes the program exit with 78, and the units
  have `RestartPreventExitStatus=78`. `tailchaser-<role> -t -c FILE` checks a
  file. An unknown key only gets a warning (`unknown setting ... (ignored)`), so
  that old configs keep working. On the ready-made image no program is
  enabled until the setup pages have written a configuration that the program
  itself accepts (`-t`).
- **The programs are not root, and the helper trusts nobody.** A new
  privileged action is a new command in `tools/tailchaser-helper`, with every
  argument checked there against what it may be; never a second sudo rule. A
  secret (the Tailscale auth key) goes to the helper on standard input, and
  is not logged or sent back to the browser.
- **A node installed with `bootstrap.sh` does not change by itself.** Without
  `make install-system` there is no helper: `sys_available()` is false and
  the admin portal shows none of the cards that need it.

## Changing or adding a setting

A setting is written down in several places; change them together:

- `src/config.c`: the default, the line that reads the key in its section, and
  the range check (`FAIL(...)`);
- `src/config.h`: the field, with a comment;
- every `config/<role>.conf.example` that has the section: the same idea per
  role, but not always word for word;
- `SETUP[]` in `src/system.c`, when the setting has no default (a REQUIRED
  line): the setup pages ask for those. They find the line in the example by
  its key, commented out or not;
- the README section that describes the behaviour, and `docs/` when the setting
  touches the API or the tag;
- the tests of that behaviour.

## Conventions

- **Prose is plain English for radio amateurs.** That covers the README,
  docs, config comments, log lines and commit messages: short sentences, about
  what happens on the air. A setting is written as `[section] key`, with its
  default in parentheses.
- **Commit subjects** are `Area: what changed, in plain words` (see `git log`).
  The body says why, what was heard or measured, and which test covers it.
- **Every source file** starts with
  `SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS`,
  in a comment.
- **A contribution from someone else** gets a line in AUTHORS:
  `Name (CALLSIGN) — what they contributed`.
- **The web SDR tools** `tools/sdrmon.py`, `devcal.py` and `sdrlag.py`
  connect to public web SDRs. `--switch` retunes such a receiver for everybody
  listening to it: don't use it unless asked.

## Installing and updating a node

On a box that already runs the program, `sudo ./bootstrap.sh <role>` is the
update:

1. It rebuilds, installs to `/usr/local/sbin` and checks the config with the
   new program.
2. It waits for an idle moment, for up to `IDLE_WAIT` seconds (300 by
   default). It asks the node's status page whether the node is idle, and it
   avoids the last minute before the hour, when the node identifies.
3. It restarts the program and waits for the reflector login. The other modes are in README.md "Installing"
and "Upgrading": `deps-only`, `upgrade`, `replace-svxlink`,
`replace-remotetrx` and `rollback`.

A node's config is in `/etc/tailchaser/<role>.conf`. It holds secrets: the
reflector password, link keys and the voice service's API key. When you read a
config on a node, leave those lines out.
