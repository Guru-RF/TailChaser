<p align="center"><img src="docs/logo.svg" alt="TailChaser — repeater software" width="560"></p>

# TailChaser

**Repeater software** for FM repeaters and simplex nodes on a reflector
talkgroup — on a Raspberry Pi with a sound card and a radio. Website:
**[TailChaser.app](https://tailchaser.app)**.

One source tree, five small C programs. Pick the one that matches the site:

| program | the site | it has |
|---|---|---|
| **TailChaser-Simplex** `tailchaser-simplex` | a simplex node: one radio, one frequency | receiver + transmitter + reflector link |
| **TailChaser-Duplex** `tailchaser-duplex` | a repeater in one box | receiver + transmitter + repeater logic + reflector link |
| **TailChaser-Receiver** `tailchaser-receiver` | the receive site of a split repeater | receiver; serves it to the transmit site |
| **TailChaser-Transmitter** `tailchaser-transmitter` | the transmit site of a split repeater | transmitter + repeater logic + reflector link; gets its receiver over the network |
| **TailChaser-SDRReceiver** `tailchaser-sdrreceiver` | an extra receiver, anywhere | no radio: listens on a web SDR (OpenWebRX, KiwiSDR, Web-888, UberSDR) and serves that to a repeater or node, which votes |

**Compatible with [SvxReflector](https://github.com/sm0svx/svxlink) and
TailchaserReflector**: the reflector link is the SvxReflector protocol
(version 3 — TLS with certificates and encrypted audio — and version 2 with a
password), Opus audio, talkgroups, monitored talkgroups with priorities. A
TailChaser node sits on a talkgroup next to SvxLink nodes and neither notices
the difference.

`tailchaser-receiver` speaks SvxLink's RemoteTrx protocol on its other side, so
it serves a `tailchaser-transmitter` **or** an SvxLink repeater with a
`TYPE=Net` receiver.

TailChaser is the merge of SVXSimplexRepeater (`svxsimplexd`) and
SVXRepeaterRX (`svxrxd`); both can be upgraded in place
([Upgrading](#upgrading-and-replacing-svxlink)).

```
                      ┌──────────────── tailchaser-duplex ────────────────┐
                      │                                                   │
  radio ─AF─► sound ─►│ gate ─► normaliser ─┬─► Opus ─► reflector         │
    └──SQ──► GPIO ───►│                     └─► repeat ─┐                 │
  radio ◄─AF─ sound ◄─│ shaper ◄─ queue ◄───────────────┴◄─ Opus ◄─ refl. │
    ◄─PTT/PA─ GPIO ◄──│ TX delay · hang · roger beep · time-out · Morse ID│
                      └───────────────────────────────────────────────────┘

  split site:   tailchaser-receiver ══ RemoteTrx (TCP 5210) ══► tailchaser-transmitter ══► reflector
                gate + normaliser                               repeat + everything on the TX side
```

## How it differs from SvxLink

TailChaser is not a fork of SvxLink and contains none of its code. It speaks
SvxLink's protocols — SvxReflector and RemoteTrx — so the two mix freely on a
talkgroup and on a split site. What is different is the scope and the defaults.

| | SvxLink | TailChaser |
|---|---|---|
| What it is | a general voice-services framework: logics, modules (EchoLink, parrot, voice mail…), TCL event scripts | one job: an FM repeater or simplex node on a reflector talkgroup |
| Programs | `svxlink` + `remotetrx`, one big configuration | five programs with configurations that look alike; each has only what its site needs |
| What reaches the talkgroup | whatever opens the squelch | only a voice: a gate with a voice detector keeps noise, dead carriers and tone bursts off the reflector (`docs/DETECTION.md`) |
| Levels | set per site with gains; every node sounds different | every over is levelled to one speech level before it goes anywhere |
| Squelch | many detectors (CTCSS, SigLev, GPIO, …) with thresholds to tune | the radio's line, a CTCSS tone found in the audio, or both — with the audio held back so the first word and the noise tail are right |
| Signal meter | SigLevDetNoise / tone, calibrated with `siglevdetcal` | SA818 RSSI, or the receiver noise — calibrated from one recording |
| Identification | spoken, from sound files and TCL | Morse on the clock; spoken announcements from text, made once a day by an online voice |
| Roger beep | TCL | built in, and it tells you where the over came from: "blop" local, "bleep blop" network |
| Radio | any, wired by you | any — and an SA818 module is programmed by the daemon itself |
| Setting up the audio | an oscilloscope, a deviation meter, or patience | every source is levelled by itself; the deviation is measured in Hz on any web SDR and the tool says what to change (below) |
| Watching and running it | log file, an editor over ssh | a status page in every program, an admin portal (configuration, restart, block receiver/transmitter), an API with keys |
| Moving over | — | `bootstrap.sh … replace-svxlink` reads SvxLink's files, takes key and certificate along, and `rollback` goes back |
| Size | C++, TCL, sound packs | about 14 000 lines of C, no interpreter in the daemon |

What SvxLink has and TailChaser does not: modules, EchoLink, voice
announcements from sound packs, APRS, scripting, DTMF command trees beyond talkgroup selection.

## Calibrating a repeater's audio without test equipment

Getting a repeater to sound like the others on the talkgroup normally takes a
deviation meter or a service monitor. TailChaser needs neither: a web SDR that
hears the transmitter is enough.

It comes down to two things, and only one of them is yours to set.

**1. Every source has one level — nothing to set.** Whatever is transmitted is
brought to the same level before it reaches the modulator:

| What is transmitted | Its level |
|---|---|
| a station on the input | normalised to `[audio] normalize_target_db` (per over) |
| audio from the talkgroup | normalised to the same target (`[tx] normalize`), looking 100 ms ahead so a programme that turns loud does not spike |
| spoken announcements | `[announce] level_db` |
| Morse, roger beep, test tones | their own fixed `level_db` |

So a quiet station, a loud one, a SvxLink node that sends 10 dB too little:
on the air they are alike, and there is no per-source gain to tune.

**2. The deviation — set once, measured in Hz.** What is left is how far full
level swings the transmitter. `tools/devcal.py` measures that on a web SDR and
says what to change:

```sh
python3 tools/devcal.py --sdr http://your.websdr.example/ --profile 70cm \
        --freq 438.800 --ctcss 131.8 --max-dev 2500 \
        --trigger "ssh node sudo systemctl kill -s USR1 tailchaser-transmitter"
```
```
carrier            +1030 Hz off (transmitter and SDR together)
CTCSS 131.8 Hz     266 Hz deviation
test tone 1000 Hz  625 Hz deviation at -20 dBFS
full level (0 dBFS) would be 6250 Hz — wanted 2500 Hz
change the transmit level by -8.0 dB: [tx] level_db -8.0 from what it is now
```

Set `[tx] level_db` (or the sound card, `[audio] playback_pct`), run it again,
and it says "that is right". That is the whole alignment. Both are in the
admin portal under *Levels*, where a change is on the air at once.

How it can be exact without a calibrated receiver: the SDR listens to the
carrier in SSB. There an FM signal is a row of tones — the carrier and, one
tone-frequency apart, its sidebands — and how strong the sidebands are next to
the carrier depends on the deviation alone (Bessel functions), not on the
SDR's gain, its AGC or how strong the signal is. The test transmission sends
1000 Hz at a known level with receiver and talkgroup muted, so nothing else is
in it.

- `--sdr` is any OpenWebRX receiver that hears you (or `TAILCHASER_SDR` in the
  environment). `--profile` is part of the name of the band profile the
  frequency is in; devcal moves its own connection to the SDR device that has
  it, and never switches a profile — that would change it for everybody
  listening. If the SDR is showing another band, it says so and stops.
- `--max-dev`: 2500 (the default). Keep it there on a wide node too; see
  below.
- `--ctcss`: the tone's deviation is measured too (it is usually made by the
  radio, so that one is set on the radio).
- `--trigger` starts the test transmission; without it devcal asks you to.
- Lowering the level makes the node quieter than neighbours that over-deviate
  into their limiter. That is them, not you.

**2500 Hz, also on a wide node.** By the book a 25 kHz channel may swing
5 kHz and a 12.5 kHz channel 2.5 kHz. Set every node to 2500 Hz anyway, also
one with `[radio] bandwidth = wide`:

| A listener whose radio is on | hears a node at 2500 Hz | hears a node at 5000 Hz |
|---|---|---|
| narrow (12.5 kHz) | clean, as loud as the repeaters | the peaks clipped and distorted: the radio's filter cuts the outer half of the signal off |
| wide (25 kHz) | clean, about 6 dB quieter than a full wide station | clean and louder |

- **Narrow is the common case now.** Many radios are set to narrow, and on
  the 12.5 kHz channels of the band plan a wide signal also spills into the
  channel next door. At 2500 Hz nobody hears distortion: a wide listener
  only turns the volume up a little.
- **One talkgroup, one level.** A simplex node carries the same talkgroup
  audio as the repeaters. At the same deviation a listener who switches
  between them hears the same loudness.
- **`bandwidth = wide` is still worth having.** On an SA818 it mostly sets
  the receive filter: a station that does swing 5 kHz comes in without being
  cut off. The transmitter stays at 2500 Hz because devcal set
  `[tx] level_db` so. A chip on wide swings much further at the same level:
  copying the levels of a node on narrow, or of another type of radio,
  over-deviates. Always measure.

The other tools:

| Tool | What it answers |
|---|---|
| **Test transmission** — `sudo systemctl kill -s USR1 tailchaser-<role>` | Keys up without the network and sends 1000 Hz, then 700 + 1900 Hz, at a known level (`[tx] test_s`, `test_level_db`). Something exact to measure. |
| **`tools/sdrmon.py`** — listens on an OpenWebRX receiver | Tunes your repeater and reference repeaters in turns and prints, for each: speech level, peaks, bass/mid/treble balance, CTCSS tone. For the test transmission: level, harmonics (over-deviation shows as distortion), and whether 1900 Hz comes back as loud as 700 Hz (pre-emphasis). |
| **Level in the log** — every over | `net: … [level −15 dBFS, peak −1]` for talkgroup audio and `rx: normaliser — speech −24 dBFS in, +4 dB, −20 dBFS out; −25 dBFS on average with the pauses` for a station on the input. "Speech" counts the loud parts of the over only, as the normaliser does; the average with the pauses is the one number to compare with the `net:` level. |
| **`ctcsstest`** — on a recording of the receiver | Whether the tone squelch would open, the tone's level and margin, and the two numbers the noise signal meter needs. |
| **`agctest`, `gatetest`, `vadtest`** — on recordings | What the normaliser and the gate would have done with real overs, before changing a live repeater. |
| **Status page / `status.json`** | Live: receive level, tone level and margin, noise level, normaliser gain, S-meter. |

`sdrmon.py` is for the other question — how do we sound next to the
neighbours:

```sh
python3 tools/sdrmon.py --sdr http://your.websdr.example/ --profile 70cm \
        --listen ON0AAA:131.8,ON0BBB,ON0CCC --seconds 240
```

Its numbers come from the SDR's audio, which has passed the SDR's own filters
and AGC: they compare stations on the same receiver, they are not kHz. For
kHz, `devcal.py`.

## What they all have in common

**The talkgroup only hears a site when somebody is actually talking.** The
radio's squelch says "there is a carrier", not "there is a voice". The gate
listens first: audio is kept in a look-back buffer, and the over is passed on —
from its first word — once a voice is heard on it. Dead carriers, kerchunks,
noise bursts and 1750 Hz tones stay local. After an over that passed, the
channel is *in conversation* for `hold_s`: the next over passes as soon as a
voice is heard on it, without the first over's wait, or after
`hold_carrier_ms` (1000) of carrier without one. A noise burst between two
overs stays off the air. A kerchunker — four dead carriers or tones within a
minute (`lockout_after`, `lockout_window_s`) — closes the input for five
minutes (`lockout_s`): nothing it hears goes anywhere then, and the status
page says so. Noise does not count, so a weak station that needs a few tries
to get through is not locked out; an over with a voice starts the count again.
`[gate] mode = monitor` passes everything and logs what *would* have been
blocked; `off` is a plain squelch. How it works and how it was measured:
[docs/DETECTION.md](docs/DETECTION.md).

**Every site sounds equally loud.** Stations arrive at very different levels —
their deviation, their microphone, the receiver's sound card. Before received
audio goes anywhere (the talkgroup, the repeater's own transmitter, the transmit
site), each over is brought to the same speech level: `[audio] normalize`
(on by default), `normalize_target_db = -20`, `normalize_max_gain_db = 30`. The
gain follows the loud parts of speech, drops fast and rises slowly (6 dB a
second). In a pause between words, frames more than 6 dB under the speech,
the level and the gain stay where they are for up to 1.5 s: the noise of a
weak station that fills the pause is not pulled up, and does not breathe
with the speech. Quieter for longer is a talker that has gone quieter, and
is followed. An empty channel's hiss is left alone. No peak comes
above `normalize_peak_db` (−1 dBFS): from 3 dB under it peaks are rounded
off, not clipped. It stays under full scale because the voice codec on the
way to the talkgroup puts a little of a peak back, and a peak sent at 0 dBFS
would come out clipped at the other end. Audio *from* the
talkgroup to the transmitter is set with the sound card level (`playback_pct`,
which sets the deviation) and `[tx] gain_db`, as before.

**A transmitter that cannot get stuck.** The PTT line is taken first and pinned
inactive before anything else is set up; a time-out limits every transmission;
the daemon exits (and systemd restarts it) when the sound card stops or the PTT
line does not respond; and whatever happens to the daemon, the service runs
`tailchaser-<role> -u` afterwards, which releases PTT and the amplifier line.

**One kind of configuration file.** `/etc/tailchaser/<role>.conf` — the same
sections with the same meaning in all of them, each program having only the
sections for the parts it has:

| section | simplex | duplex | receiver | transmitter |
|---|:-:|:-:|:-:|:-:|
| `[reflector]` the talkgroup link | ● | ● | | ● |
| `[uplink]` `[siglev]` serving a transmit site | | | ● | |
| `[receiver]` where the receive site is | | | | ● |
| `[radio]` SA818 channel, GPIO lines | ● | ● | ● | ● |
| `[tx]` `[ident]` carrier timing, Morse ID | ● | ● | | ● |
| `[repeater]` roger beep | | ● | | ● |
| `[gate]` `[dtmf]` the squelch gate | ● | ● | ● | (DTMF commands) |
| `[audio]` sound card, normaliser | ● | ● | ● | ● |
| `[status]` `[gpio]` `[log]` | ● | ● | ● | ● |

Every setting is explained in `config/<role>.conf.example`. A file with its
REQUIRED lines still commented out is refused (exit 78, no restart loop): a box
that was not set up does not transmit. `tailchaser-<role> -t -c FILE` checks a
file.

**A status page** on port 8080 (`/` and `/status.json`): the links, an S-meter,
the last overs with what the gate made of each, what was transmitted.

## The repeater roles

`tailchaser-duplex` and `tailchaser-transmitter` are repeaters:

- what a station says on the input is transmitted again **and** sent to the
  talkgroup; what is said on the talkgroup is transmitted;
- **a station on the input wins** over the talkgroup: a talkgroup over that
  arrives while somebody is on the input is not transmitted (the log and the
  status page say so);
- the carrier comes up `[tx] delay_ms` (300) before the audio — nothing is
  lost, the audio waits — and stays up `hang_ms` (3000) after the last audio;
- **the station does not hear its own tail**: the transmitter runs behind its
  receiver (the tone decoder, the first over's look-back, the TX delay, the
  sound card), so when a station on the input unkeys, the end of its over is
  still waiting to go out. That is dropped and the roger beep comes at once
  (`[gate] tail_silence`, on). The cost is the last moment of an over:
  stations soon learn to wait a breath before letting go. `false` sends every
  over to its last word, and the station hears that last bit come back;
- **an over from the network** ends with the "bleep blop", one from the
  repeater's own input with the roger beep;
- **which repeater an over from the network came through** can be sent in fast
  Morse after it instead: ON0OST → `OST` (`[repeater] net_call = true`, off
  by default; 34 wpm), in place of the "bleep blop". A station that is not on a repeater is sent by its whole
  callsign (`net_call_full`; off, it gets the bleep blop). A station on the
  repeater's own input gets the roger beep. The Morse is
  dropped when somebody talks again before it. `net_call_when = before` sends
  it ahead of the over instead (the speech waits in a buffer, and the bleep
  blop follows the over); `net_call_once = true` only when it is another
  repeater than the one sent last;
- **one level on the transmitter**: talkgroup audio is levelled like a station
  on the input (`[tx] normalize`), announcements and Morse have their own fixed
  levels — so the only thing left to set per site is the deviation
  (`[tx] level_db`, and `[audio] playback_pct` for the coarse step), once;
- a **roger beep** follows every over with a voice on it: "blop" after a
  station on the input, "bleep blop" after one from the talkgroup — so you
  hear where it came from (`[repeater] roger_tones`, `roger_net_tones`). A
  noise burst or a kerchunk that got through gets none: the over needs
  `roger_min_voice_ms` (500) of voice;
- the **time-out** (`[tx] timeout_s`) counts for as long as the transmitter is
  busy without a pause; after it the carrier drops until whoever was talking
  has stopped;
- the callsign goes out in **Morse on the clock** (`[ident]`), over whatever is
  being transmitted;
- DTMF `91<talkgroup>#` selects a talkgroup, as on an SvxLink node.

A power amplifier is switched with `[radio] pa_line`: taken just before PTT,
released just after. `refresh_after_tx = true` gives the SA818 its filter
settings again after every transmission, for a module that loses them next to
a PA. `[tx] preemphasis = true` does the 6 dB/octave pre-emphasis in software
for a module whose own is bypassed; `limit_db` puts a ceiling on what goes to
the modulator. An SA818 whose high-pass or low-pass is bypassed (`[radio]
filter_highpass`, `filter_lowpass` = 1) gets the voice band in software
instead, both ways: 300 Hz up and 3000 Hz down, 24 dB/octave, on what it
receives (after the hiss and the tones were measured) and on what it transmits.
Without it a module that passes the audio flat transmits everything up to
8 kHz, lifted by the pre-emphasis: a wider signal. On an SA818Pro on 2 m that
was set up like this (filters off, emphasis in software, `bandwidth = wide`)
a 1 kHz tone at full level gave 1.1 kHz deviation, clean, measured with a
PortaRF; the TLV320AIC3204's line output clips a little above that, so more
gain gives distortion, not deviation. `tests/band.py`.

**More punch on the air** (`[tx] compress`, off): the speech that is
transmitted goes through a compressor, 2:1 above -10 dBFS (on speech the
normaliser brought to -20) and then 3 dB up. Its loud parts come down, the
rest comes up: about 3 dB louder at the same peak deviation. A look-ahead
limiter (5 ms) then holds the peaks under `limit_db` by turning the gain down
just before a peak, not by clipping it. With `[tx] limit_emphasis = true` it
measures them as the radio's own pre-emphasis will make them, so that a
sibilant does not over-deviate. Morse, beeps and the test tones are not
compressed: the test transmission still measures the deviation as it is.
`agctest -c 2,-10,3 -l -3,e` does the same to a WAV file.

`[radio] type = none` is for a radio that needs no programming — only its
audio and its squelch / PTT lines are used.

**Not there yet**

- **A carrier squelch for a radio without a squelch line.** Such a receiver
  needs a CTCSS tone on its input (`[ctcss]`, below). (A squelch made from
  the receiver's hiss exists, but only in `tailchaser-sdrreceiver`.)
- Voice announcements, SvxLink modules (parrot, EchoLink, ...): none. The
  identification is Morse.

## Installing

### The ready-made image

An SD card image for a Raspberry Pi (64-bit: Pi 3, 4, 5, Zero 2 W) on a
network cable. It is Raspberry Pi OS Lite (Debian 13 "Trixie") with the five
programs built and installed, and none of them started: what the box is, is
asked in a browser.

1. Take `tailchaser-<version>-rpi-arm64.img.xz` and its `.sha256`, or build
   them (below).
2. Write it to the card, with Raspberry Pi Imager ("Use custom") or by hand:

   ```sh
   sha256sum -c tailchaser-<version>-rpi-arm64.img.xz.sha256
   xz -dc tailchaser-<version>-rpi-arm64.img.xz | sudo dd of=/dev/sdX bs=4M conv=fsync status=progress
   ```

3. Card in, network cable in, power on. The first boot asks nothing. It takes
   a little longer than the later ones, because the filesystem grows to the
   size of the card.
4. Open `http://tailchaser.local:8080/admin` (or the address the router gave
   the box). Log in with `admin` / `admin`, from the local network, and choose
   a password.
5. **Set up this box:**
   - what it is: a simplex node, a repeater, a receive site, a transmit site
     or an SDR receiver;
   - its sound card: the WM8960 audio HAT, the module with the TI codec
     (TLV320AIC32x4), or another card that works by itself (USB); and whether
     it is the repeater board, whose bypass relays (GPIO 7 and 8) are then
     switched off at every start;
   - the settings that have no default: the reflector and the callsign there,
     the talkgroup, the frequencies, the callsign sent in Morse.

   *Show the whole configuration first* shows the file that would be written,
   to change anything else in before the start (the GPIO lines, a tone).
6. *Set up and start.* The program checks the configuration first; what it
   refuses is not written. Then the program is enabled and started. With a new
   sound card the box restarts once, which takes about a minute. Log in again
   with the same password: from here on it is
   [the admin portal](#the-admin-portal-and-the-api) of that program.
7. **Set the levels**, under *Levels* on that page: the input level is
   measured while you talk on the node's frequency for half a minute, the
   output level is set by hand against a receiver next to you. See
   [Tuning](#tuning).

Until the setup is done the box runs no radio program at all: it does not
transmit.

**When the program does not come up** — the wrong sound card, an SA818 that
does not answer — its pages would be gone with it. So the box watches the
start: a program that gives up, that is started again three times, or whose
sound card is not there, is stopped and disabled again, and the setup pages
come back with what the program said. That takes half a minute or so; two
minutes is the longest it waits for a program to stay up.
Start again from there; *Start from the configuration that is on the box
already* keeps what was filled in.

**Set up again** (the admin portal, *This box*) brings the setup back later:
for another kind of box or another sound card. It asks for the admin password,
stops the program, and the node is off the air until the setup is done. The
configuration files stay on the box.

What the image is, apart from that:

- **Ethernet, with DHCP.** Wi-Fi is switched off (`dtoverlay=disable-wifi` in
  `/boot/firmware/config.txt`; take the line out for Wi-Fi) and the Bluetooth
  services are masked.
- **Nobody can log in** until you add an SSH key on the admin pages: the user
  is `sysop`, its password is locked, the SSH server is off and takes keys
  only. The first key switches the server on. `sysop` may use `sudo`.
- **Tailscale is installed and off**, until a tailnet is joined on the admin
  pages (with a login link or an auth key).
- The serial port is free for the SA818 and the Pi's own audio is off, as
  `bootstrap.sh` does it on a node.
- The source is in `/opt/tailchaser`, a git checkout. An update is the same as
  on any node: `cd /opt/tailchaser && sudo git pull && sudo ./bootstrap.sh <role>`.
- Raspberry Pi Imager's own settings (a host name, a user, a key) still work:
  cloud-init is as Raspberry Pi OS has it.

Building the image, on a Linux machine:

```sh
sudo image/build.sh          # image/out/tailchaser-<version>-rpi-arm64.img.xz
```

It downloads the latest Raspberry Pi OS Lite (checked against its SHA-256),
builds TailChaser inside it and installs Tailscale from Tailscale's package
repository. It needs root (loop devices, a chroot) and, on a machine that is
not arm64, `qemu-user-static` with binfmt_misc. The top of `image/build.sh`
lists the packages and the settings (`TAILCHASER_HOSTNAME`, `TAILCHASER_WIFI=1`,
...); `image/customize.sh` is what is done inside the image, with the reasons.

### On a Raspberry Pi OS of your own

On Raspberry Pi OS / Debian Bookworm or Trixie, with a WM8960 Audio HAT and the
SA818 on `/dev/serial0`:

```sh
git clone https://github.com/Guru-RF/TailChaser && cd TailChaser
sudo ./bootstrap.sh simplex          # or duplex | receiver | transmitter
sudo nano /etc/tailchaser/simplex.conf   # the lines marked REQUIRED
sudo reboot
```

`bootstrap.sh <role> deps-only` builds and installs without touching the
firmware configuration or enabling anything. Other sound cards work too — the mixer is then left
alone (`playback_pct` / `capture_pct` apply to a WM8960 and to the TI
TLV320AIC3204; set the levels of another card with `alsamixer`).

Which hardware, when it is not the WM8960 module:

| | |
|---|---|
| `sudo AUDIO=tlv320 ./bootstrap.sh <role>` | the audio module with the TI codec (TLV320AIC3204, on the RF.Guru Pi Zero hotspot HAT): no driver to build. A new box gets TailChaser's own overlay in `config.txt` (`gpio=26=op,dh` and `dtoverlay=tailchaser-audiosense`, from `system/overlays/`): it is the kernel's `audiosense-pi` without the reset line, because kernel 6.18 holds the codec in reset through it (no sound card, I2C error -121). The firmware releases the reset (GPIO 26) instead. A box that already has `dtoverlay=audiosense-pi` keeps it. The codec starts with all its routes off; TailChaser switches them at every start (radio audio in on IN1_L, out on LOL) and sets the two levels |
| `sudo BOARD=rptr ./bootstrap.sh <role>` | the repeater board: its two bypass relays (GPIO 7 and 8) are switched off at every boot, so audio and PTT go through this box |

On a box that is already set up the installer sees both for itself: the
sound card that is loaded, and the relays from the old setup's
`/usr/sbin/repeater`. And it checks that the sound card will be there after
a reboot — where nothing in `config.txt` loads it, `tailchaser-soundcard.service`
does, before TailChaser starts, and runs the site's mixer script
(`/usr/sbin/repeater_volume`) when there is one. What it does is in
`/etc/tailchaser/soundcard.conf`.

By hand: `make && sudo make install ROLE=simplex` (needs `libasound2-dev
libopus-dev libgpiod-dev libssl-dev`; libgpiod 1.x and 2.x are both supported).

A node installed this way has no Tailscale and no SSH keys in its admin
portal: those need root, and the program has none. `sudo make install-system`
adds them (see [The box itself](#the-box-itself-tailscale-ssh-keys-reboot)).

### A split repeater

On the receive site, `/etc/tailchaser/receiver.conf`:

```ini
[uplink]
listen_port = 5210
auth_key    = a-long-shared-secret
[radio]
freq_rx     = 431.2000
ctcss_rx    = 131.8
```

On the transmit site, `/etc/tailchaser/transmitter.conf`:

```ini
[reflector]
domain      = be.svx.link
callsign    = ON0XXX
default_tg  = 8
[receiver]
host        = on0xxx-rx.example.org
auth_key    = a-long-shared-secret
[radio]
freq_tx     = 438.8000
ctcss_tx    = 131.8
[ident]
callsign    = ON0XXX
```

The transmitter connects to the receiver and reconnects by itself. The link
carries uncompressed audio by default (`codec = S16`, 256 kbit/s — fine on a
LAN); `codec = OPUS` for a slow link.

### A receiver that is not an SA818

`-receiver`, `-duplex` and `-simplex` take any receiver whose audio is on the
sound card. What opens the squelch is one of:

| The receiver | `[radio]` | `[ctcss]` |
|---|---|---|
| SA818 (it decodes the tone itself) | `type = sa818`, `ctcss_rx = 88.5`, `cos_line = 12` | `detect = false` |
| A set with a squelch line, no tone decoder | `type = none`, `cos_line = <gpio>` | `detect = true`, `tone = 88.5` — line and tone must agree |
| A set with only audio | `type = none`, `cos_line = none` | `detect = true`, `tone = 88.5` — the tone alone |

```ini
[radio]
type     = none
cos_line = none

[ctcss]
detect   = true
tone     = 79.7

[audio]
deemphasis = true      ; only for audio straight from a discriminator
```

The tone squelch is optional and off by default. It finds the tone in about
0.3 s and holds the audio back by as much (`delay_ms`), so the first word of
an over is not lost and the noise after the carrier drops is not passed on.
It tells its tone from the next one in the CTCSS table and filters it out of
the audio. A set like this has no RSSI either: `[siglev] mode = noise` makes
a signal meter out of the receiver's hiss above the speech band — the
stronger the station, the quieter it is — as SvxLink's noise detector does.
Its two ends are the set's own: `noise_open_db` is the hiss with the squelch
open and nobody there (reads 0), `noise_full_db` the hiss under a strong
station (reads 100); `/status.json` shows the hiss live as `noise.level_db`.
The status page draws 0..100 as S1..S9+60, and the reflector is told the
same number — so leave `[status] rssi_lo`/`rssi_hi` out on such a set.
`/status.json` shows the tone level and its margin over the noise
live under `"ctcss"`; `./ctcsstest -f 79.7 recording.wav` does the same for a
16 kHz recording of the receiver. The gate still decides whether what came
through is a voice.

### Morse on the clock, and a voice

The callsign goes out in Morse on the clock (`[ident] interval_min`: 60, 15,
whatever the licence asks). On a repeater it is
sent over whatever is on the air; while somebody is talking it is `[tx]
duck_db` (12 dB) quieter, and it comes back up when they stop. When the Morse
(or an announcement) is all there is — nobody has talked — the carrier drops
as soon as it is out: `[ident] hang_ms` (0; -1 keeps it up for `[tx] hang_ms`,
as after an over).

The node can also say something: `[announce]`, every `interval_min` (15 by
default) and not when the Morse is due — unless `with_ident = true`, which
puts it right after the Morse. The two clocks are independent: Morse every
quarter and the voice on the hour after it is `[ident] interval_min = 15`,
`[announce] interval_min = 60`, `with_ident = true`. The text is yours, with
`%CALL`, `%TIME` and `%DATE` in it; `tailchaser-announce` turns it into speech
once a day with an online voice service (an OpenAI-compatible one, or
ElevenLabs — `provider`, `token`, `voice`) and the daemon plays the file for
the time that has come. No file, or one that is not from today, and nothing
is said.

```ini
[announce]
enabled  = true
text     = "This is %CALL, the repeater of Opwijk. It is %TIME."
provider = openai
token    = sk-...
busy     = wait        ; only in a quiet moment — or: duck, under the conversation
```

```sh
sudo -u tailchaser tailchaser-announce -c /etc/tailchaser/duplex.conf --dry-run   # the texts
sudo systemctl enable --now tailchaser-announce@duplex.timer                      # every day
```

With `busy = wait` an announcement that finds the frequency in use waits up to
`wait_s` for the carrier to drop and is left out otherwise. When a station
keys up while it plays, it goes under them like the Morse does.

How it is said:

| `[announce]` | |
|---|---|
| `call_spelling = phonetic` | `%CALL` as "Oscar, November, Zero, …" instead of letter by letter |
| `time_style = spoken` | `%TIME` as "quarter past two" instead of 14:15 (English) |
| `%PAUSE` in the text, `pause_ms` | a pause: `This is %CALL, %PAUSE it's %TIME`. The parts are spoken separately and joined, so it works with every voice service. The comma before it stays: the voice then says the callsign as a sentence that goes on |
| `level_db` | how loud, dBFS RMS like `[audio] normalize_target_db` (−16; −8 is about as loud as a station). The peaks of a synthetic voice go under a limiter |
| `speed` | slower or faster speech (ElevenLabs 0.7–1.2, e.g. `0.8`) |
| `voice`, `model`, `style`, `url` | which voice; for ElevenLabs `voice` is the voice id |

Every different phrase is asked for once and kept, so a text with the time in
it costs one day of requests and nothing after that. The token is sent only
to an `https://` address.

And `sudo systemctl kill -s RTMIN+1 tailchaser-<role>`
sends the fast Morse other repeaters put before this one ("ORA" for ON0ORA).

To hear an announcement without waiting for the quarter:
`sudo systemctl kill -s USR2 tailchaser-<role>` plays the next one now (in a
quiet moment, like the real one).

### Advice to a station on the input

A station that calls on a quiet repeater and sounds wrong is told so, once,
right after its over (after the roger beep): `[advice]`, on by default.

| what | how the node knows |
|---|---|
| its audio clips | the over reached full scale at the sound card while its speech was loud, and the input is not too hot for everybody (no two of the ten overs before it clipped as well — then `[audio] capture_auto` is the answer) |
| its audio is too low | its speech is `low_db` (10 dB) or more under the usual level at this receiver: the median of its last 20 overs, once 8 are known. Or its voice is so weak that the gate kept the call off: an opening longer than `blocked_s` (5 s), not a tone and not silence, `low_db` under that usual level. Hiss from a weak signal is louder than that, a dead carrier is near silence: those are not told |
| its signal is too wide | only with an SDR that hears the input. One on the USB port measures the peak deviation from its own discriminator (more than `wide_hz`, 3500 Hz; on a 25 kHz node set 6000). A web SDR (OpenWebRX) gives no deviation, its audio has passed its AGC, but its waterfall shows how wide the signal is: wider than our own transmitter there by `wide_margin_hz` (3000 Hz) — a simplex node's SDR hears it, and learns from its transmissions with a voice on them (not the Morse) what narrow looks like — or, with nothing to compare, wider than `wide_width_hz` (16 kHz) |

The usual levels are kept in `/var/lib/tailchaser/advice-<role>.state`, so
a restart does not start them again from nothing.

Only an over that came after `quiet_s` (60 s) of silence is judged — somebody
calling, not a QSO that is going on — and the node says something at most once
in `every_min` (10) minutes. It waits for a quiet moment and gives up after
30 s.

It is said with a voice clip when there is one: `tailchaser-announce` makes
`advice-clip.wav`, `advice-low.wav` and `advice-wide.wav` in `[announce] dir`
from `[advice] clip_text`, `low_text` and `wide_text` (English texts of its own
when those are not set), with the voice service of `[announce]` — also when
`[announce] enabled` is false. Once is enough; they do not get old:

```sh
sudo -u tailchaser tailchaser-announce -c /etc/tailchaser/duplex.conf --advice
```

Without a clip the word goes in Morse, at the `[ident]` speed and pitch:
`CLIP`, `LOW` or `WIDE`. When the station's radio sent its callsign in a data
frame (docs/SUBAUDIO-INPUT.md, `[subaudio] input = true`), the callsign comes
first, in Morse: `ON4ABC LOW`.

On a split repeater the receive site measures and the transmit site judges
and speaks: the receiver sends its figures for each over in the line of text of
the squelch message (RemoteTrx 2.8), as `tailchaser:over voice=1 speech=-31.5
clip=0 dev=-1 width=-1` (for a call its gate kept off, also `blocked=1`, how
long, how much voice, the level and whether it was a tone). A web SDR's figures come as late as it is behind
(`lag_ms`), and the node waits for them. The log says what was measured and
why something was said:

```
advice: the station on the receiver here — its audio is too low (speech -38 dBFS, the usual here -23 dBFS)
advice: told the station that its audio is too low — in Morse
```

An over that was judged and found right says so too, with its figures
(`nothing to say (speech -24 dBFS, the usual here -23 dBFS)`).

`status.json` has `advice`: how often, the last time, what and to whom.
`[advice] enabled = false` turns it off.

### A parrot, for hearing yourself

`[parrot] enabled = true` (simplex nodes, off as it comes) makes the node a
parrot: every over is kept, up to `max_s` (15 s), and played back on the air
as soon as it has ended. It goes through the transmit path of talkgroup audio
— levelled, compressed, limited — so what comes back is what the stations
around the node hear of the talkgroup. Nothing goes to the talkgroup and
nothing from it is transmitted while it is on. For setting up the node: talk,
and listen or measure the deviation of your own voice (a PortaRF, a deviation
meter). The log says `parrot: 3.0 s kept — played back now`, then
`net: PARROT on TG ...`. `tests/parrot.py`.

### What the reflector shows of the station

With the login the node sends its node information, as SvxLink does from
`NODE_INFO_FILE`: place, sysop and position (`[reflector] location`, `sysop`,
`latitude`, `longitude`, `locator`), and for the receiver and the transmitter
the frequency, the CTCSS tone, and which tone opens the home talkgroup — taken
from `[radio]` and `[ctcss]`. `[location]` adds what the program cannot know:
`power_w`, `antenna`, `antenna_height_m`, and the frequencies and tones of a
radio it does not program or a receiver at another site.

While it runs the node also tells the reflector, as an SvxLink node does, what
its receivers hear: per receiver the signal (0..100), whether its squelch is
open and whether it is the one listened to — and whether the transmitter is on
the air. The reflector passes that on in its status, where a dashboard can
show it. A node that votes lists every receiver under its own letter: `A` the
one in the box, `B`, `C`.. those of `[receiver]`, `[receiver2]`.. by their
`name`. A change goes out at once, the signal twice a second during an over.
(With a password login, the old protocol, the node sends no node information:
the values go out, but without the receivers' names to go with them.)

### The reflector login

With a certificate (the default): on its first connection the node makes a key
and sends a signing request; the reflector's sysop signs it and from then on
the node logs in by itself, renewing in time. Key and certificate live in
`/var/lib/tailchaser/pki` — back that directory up. For a reflector that still
uses passwords: `[reflector] auth_key`.

The reflector is checked too. Its CA bundle is kept from the first connection
(`ca-bundle.crt` in the same directory) and from then on the reflector has to
show a certificate from that CA, made out to its name (`verify_host`); a
different bundle that is offered later is put aside as `ca-bundle.crt.offered`,
not believed. A node that holds a certificate refuses to fall back to the old
protocol without encryption. When the reflector really gets a new CA, the log
says which file to move.

### An amplifier

`[radio] pa_line` is a second output for a power amplifier. It goes up just
before the PTT and down just after it; with `pa_delay_ms` it is a sequencer
instead — the exciter first, the amplifier that many milliseconds later, and
off again before the exciter. Keep `[tx] delay_ms` at least as long.

### Data under the voice

`[subaudio] enabled = true` adds a short data frame to what is transmitted,
the way RDS sits under broadcast FM: at 260 to 300 Hz, between the highest
CTCSS tone and the voice, 30 dB under full transmit level (`level_db`, -30).
A frame says this node's callsign, SvxLink, the talkgroup and who is talking
(the node a talkgroup over came from), and has four flags for a receiver to
show the station that is talking: its audio clips at the repeater's input,
it is off frequency, it deviates too wide, and "this is a repeater". A
repeater sets "clips" from the moment it is known, and in the tail after the
over; off frequency and too wide are defined but not sent yet. While it is
on, the voice below 300 Hz is taken out and the limiter leaves room for the
data's peak, about 1 dB. A radio without a decoder hears at most a low murmur.
It is off as it comes. The format is SmartSPOT's, with the flags added; it and
how to receive it are in [docs/SUBAUDIO.md](docs/SUBAUDIO.md). It took the
place of the callsign tag (`[tag]`), which is gone; an old `[tag]` section is
ignored.

`[subaudio] input = true` (false) is the other direction. A user's radio that
knows the format (a PortaRF, a SmartSPOT) sends a frame under its own voice:
its callsign, what radio it is, its firmware and its power. The node reads it
on its receiver. It writes one line in the log per over (`rx: station ON4XXX —
PortaRF, firmware 1.2.3, 5 W`), and the status JSON has the station while it
talks (`station`) and in the last overs (`history[].station`). A repeater that
also sends its own frame names the station in it. The frame itself is not
sent on: with `input` on, everything below 300 Hz is taken off the audio
before it goes to the transmitter, the talkgroup or the repeater a receiver
serves. Nothing new goes to the reflector. It works on every program that has
a receiver. A receive site tells its transmit site what the frame said over
their link (RemoteTrx 2.8; an older program at either end, or a link at 2.7,
works as before and learns nothing), and the transmit site shows and names
the station like a repeater with its own receiver. The status page has the
station on its Receiver card and in a column of "Heard on the radio". A radio
with GPS whose operator switched it on also says where it is, in every second
frame, so in overs of 11 s and longer. The node logs it (`rx: station ON4XXX
at 51.21944 N, 2.89721 E`), has it in the status JSON (`station.position`:
`lat`, `lon`, `heard`) and shows it on the status page as a link to
openstreetmap.org. It goes nowhere else: not to APRS, not to the reflector.
A frame
of another node on the input (a repeater, a hotspot) is not a station about
itself and is dropped. The
frame is in [docs/SUBAUDIO-INPUT.md](docs/SUBAUDIO-INPUT.md), and how it is
built in, with what was measured, in
[docs/SUBAUDIO-INPUT-IMPLEMENTATION.md](docs/SUBAUDIO-INPUT-IMPLEMENTATION.md).
No radio sends it yet: it was tested with files only. The first radio to try
it with is a Radtel RT-950 Pro on Ferrite firmware:
[docs/SUBAUDIO-INPUT-RT950.md](docs/SUBAUDIO-INPUT-RT950.md) says what that
takes. An SA818 passes 260 to 300 Hz with its three filters bypassed (`[radio]
filter_emphasis`, `filter_highpass` and `filter_lowpass` all 1), as seen on
the test nodes.

## Upgrading and replacing SvxLink

One command takes the settings (and the reflector key and certificate) over,
stops the old program and starts the new one. If the new one does not come up —
or does not log in on the reflector within a minute — the old one is put back.

```sh
sudo ./bootstrap.sh simplex  upgrade             # from svxsimplexd
sudo ./bootstrap.sh receiver upgrade             # from svxrxd
sudo ./bootstrap.sh simplex  replace-svxlink     # from SvxLink: SimplexLogic + ReflectorLogic
sudo ./bootstrap.sh receiver replace-remotetrx   # from SvxLink's remotetrx
sudo ./bootstrap.sh <role> rollback              # back to what ran before
```

Nothing of the old setup is removed. An SvxLink *repeater* (RepeaterLogic) has
no automatic take-over yet: write `duplex.conf` or `transmitter.conf` from the
example, and copy the node's key and certificate from SvxLink's
`CERT_PKI_DIR` to `/var/lib/tailchaser/pki` so the reflector keeps knowing it.

**What SvxLink's unit did before it started.** On some boards SvxLink's
unit loaded the sound card (a WM8960 as a run-time overlay), set the mixer
and switched a relay in its `ExecStartPre=` lines — with SvxLink off the box
works until the next reboot, and then finds no sound card. `bootstrap.sh`
takes the sound card, the repeater board's relays and the mixer script over
in `tailchaser-soundcard.service` (see Installing). Anything else in
`systemctl cat svxlink` is yours to keep; reboot once to see the box come
back by itself.

On a box that already runs the program, `bootstrap.sh <role>` is an update:
rebuild, install, check the configuration, restart.

## Watching it

```sh
journalctl -u tailchaser-simplex -f
```

```
rx: 4.72 s passed — voice after 180 ms, stream delay 180 ms [speech, voiced 2140 ms, level -27 dBFS, rssi 121] -> TG 8
rx: 0.42 s BLOCKED — no voice [noise, voiced 0 ms of 380 ms loud, level -31 dBFS, peak -24 dBFS]
net: ON4ABC on TG 8, 12.3 s — transmitted
tx: off after 13.6 s
```

`-v` (or `[log] level = debug`) adds one line per event, including what the
normaliser did with each over.

## Listening in

`[status] monitor = true` puts a **Listen** card under the signal meter of
the status page, with **Input** and **Output** under each other: the audio
of the receiver (all of it, squelch open or not) and of what goes to the
transmitter, in the browser. Each is off until it is switched on, and has a
level meter (dBFS, with a peak mark), a spectrum of 0 to 8 kHz and a mute
button — muted, the meter and the spectrum keep running. For setting a node up and
for finding out why something sounds the way it does — is the hiss there, is
the tone, what does the normaliser make of a quiet station, what does an
announcement sound like before the radio.

It is off unless it is turned on: whoever can open the status page can then
listen (four listeners at most). The streams are websockets,
`ws://<node>:8080/monitor/rx` and `/monitor/tx`: binary messages of 16-bit
little-endian mono PCM at 16 kHz, so a script can record them too. A
transmit site's input is the receiver that has the over; a receiver has an
input only.

## More receivers: voting, and a receiver on a web SDR

A repeater or a node can listen with more than one receiver. Up to four
receivers elsewhere, `[receiver]` and `[receiver2]` to `[receiver4]`, of
either kind and in any mix: a `tailchaser-receiver` on another hill, or a
**`tailchaser-sdrreceiver`**: a receiver without a radio, that listens to
the frequency on a web SDR. A duplex or simplex node has them next to the
radio in the box (five in all); a transmit site has nothing else — and its
only receiver may well be a web SDR: a repeater with no receiver of its own.

```
                        ┌─ the receiver in the box / the receive site
 station ──► on the air ┤                                              ├─► voter ─► repeated, talkgroup
                        └─ web SDR ─► tailchaser-sdrreceiver ─ 5211 ───┘
```

**tailchaser-sdrreceiver** (`sudo ./bootstrap.sh sdrreceiver`, settings in
`/etc/tailchaser/sdrreceiver.conf`) needs no hardware and can run on the same
box as the repeater, or anywhere else.

| | |
|---|---|
| **Web SDRs** | `[sdr] type =` `openwebrx` (OpenWebRX and OpenWebRX+), `kiwisdr`, `web888`, `ubersdr`. One connection, narrow FM on `[sdr] freq` — for a repeater that is its **input** frequency. |
| **A good guest** | It is one of the SDR's listeners, all day: ask the owner. It never changes what listeners share — on an OpenWebRX with several devices it moves its own connection to the device that is on the band, and waits when none is. A KiwiSDR or Web-888 with a time limit wants the owner's password (`[sdr] password`); an UberSDR's hourly session limit is answered by connecting again. |
| **Squelch** | A web SDR gives audio only, so the squelch is made from it: an FM receiver without a carrier hisses, a carrier quiets it (`[sdr] squelch_open_db` / `squelch_close_db`; the status page shows the hiss). `[ctcss] detect` adds the tone, so it opens for the same stations as the repeater. |
| **Signal strength** | From the same hiss: full quieting = 100 (`[siglev]`). That is what the repeater votes with. |
| **Then** | the same as a receive site: the gate (a voice, not a carrier), levelling, DTMF, the RemoteTrx link on `[uplink] listen_port` (5211), a status page (8081). |

**Voting** (in tailchaser-transmitter, -duplex and -simplex, `[voter]`):

- The receiver that hears a station first has the over.
- Another one takes it when it hears the station clearly better for a while
  (`margin`, `hold_ms`; `switch = false` turns that off) — but only between
  receivers that are in step. A web SDR, a second or more behind, never takes
  a running over: the listener would hear the last words twice
  (`switch_lag_ms`). It is there for what the other receivers do not hear.
- **How far behind a web SDR is** does not change from over to over, so it can
  be measured once and written down: `lag_ms` in that receiver's section.
  `tools/sdrlag.py`, run on the node, starts the test transmission, listens to
  the transmitter on the web SDR and times the tone:

  ```sh
  sudo python3 tools/sdrlag.py --sdr http://your.websdr.example/ --profile 70cm-high \
       --freq 438.800 --trigger "systemctl kill -s USR1 tailchaser-transmitter"
  ```

  That is for an OpenWebRX receiver. A KiwiSDR, a Web-888 and an UberSDR are
  timed on the time signal DCF77 instead (Europe), with nothing transmitted:
  `python3 tools/sdrlag.py --type kiwisdr --sdr http://kiwi.example:8073`.
  Measured in November 2026, the receiver and the internet without our own
  buffer: OpenWebRX about 0.7 s, KiwiSDR and Web-888 60–90 ms, UberSDR about
  30 ms. Add `[sdr] buffer_ms` (300) and, with a tone squelch, `[ctcss]
  delay_ms` (300); sdrlag does that sum (`--buffer-ms`, `--ctcss-delay-ms`).

  Without `lag_ms` the voter learns the delay from the overs two receivers
  share (`voter.receivers[].lag_ms` in `/status.json` shows what it has); with
  it, the late copy of an over is known for what it is from the first over
  on, and a simplex node stops ignoring that receiver exactly that long after
  its own transmission instead of `tx_blank_ms`.
- A receiver on the internet is late — a web SDR by a second or two. What it
  still brings of an over that has ended on another receiver is the same over,
  and is not repeated; only when it goes on for longer than it was late is it
  a station the other receiver lost, and it gets the over. How late each
  receiver is, is learnt as it goes.
- On a simplex node the other receivers hear the node's own transmitter, late:
  they are not listened to during a transmission and `tx_blank_ms` after it.

The status page and `/api/v1/status` (`voter`) say which receiver has the over
and how many each has had; the log says where every over came from.

Not tested against the real thing yet: KiwiSDR, Web-888 and UberSDR are
written from their source code and tested against stand-ins only. OpenWebRX
is tested on a live receiver.

## A receiver on the USB port: RTL-SDR and HydraSDR RFOne

A receive site does not have to be an SA818 or a radio on a sound card. With
an `[sdr]` section, `tailchaser-receiver` listens with an SDR on the USB port:

```ini
[sdr]
type = rtlsdr        # or hydrasdr
freq = 431.200       # the repeater's input
```

The radio's own command line tool gives the samples (`rtl_sdr` from the
`rtl-sdr` package, `hydrasdr_rx` from
[hydrasdr/rfone_host](https://github.com/hydrasdr/rfone_host)); no library of
either is linked. The FM receiver is made in TailChaser: the channel is
mixed out of the spectrum, filtered, demodulated and de-emphasised. From
there on it is the receive site you know — squelch and signal strength from
the hiss as with a web SDR, `[ctcss] detect` for the tone, the gate, the
link to the repeater, voting. Nothing is late: such a receiver is in step
with the others, so the voter may hand it a running over. No sound card, no
hat, no GPIO: any Linux box with a USB port will do, and
`tailchaser-sdrreceiver` takes the same two types.

The two are not the same kind of radio:

| | RTL-SDR (Blog V3 / V4 and the like) | HydraSDR RFOne |
|---|---|---|
| What it is | a TV stick put to better use: **the budget receiver** | a measuring receiver: **the engineering one** |
| Converter | 8 bit — about 50 dB between the weakest and the strongest signal it can hold at once | 12 bit at 20 MS/s — 80 dB dynamic range, 10.4 effective bits |
| Front end | a tuner chip and nothing before it | tracking filters before the tuner; 3.5 dB noise figure, +35 dBm IIP3 |
| Frequency | 1 ppm with a TCXO (ask for one: a stick without is 20 kHz off on 70 cm; `ppm` corrects) | 0.5 ppm, and a 10 MHz reference input for a GPSDO |
| Range | about 24–1766 MHz | 24–1800 MHz, three antenna inputs |
| Samples | 240 kS/s is enough here: little processor, a Pi Zero does it | 2.5 MS/s at least: wants a Pi 4 or better |
| Extras | bias tee (V3 / V4) | bias tee, clock outputs, GPIO, expansion boards |
| Price | a few tens of euros | several times that |

What that means on a hill:

- **RTL-SDR**: fine where the band is quiet — a receive site of its own, away
  from the transmitter, or a fill-in receiver in a valley. On a site with a
  transmitter, pagers or broadcast next door it goes deaf when they key: 8
  bits cannot hold a strong signal and a weak one together. A cavity or a
  band-pass filter in front of it is not a luxury.
- **HydraSDR RFOne**: for the site where that matters, and for the receiver
  you want to trust the numbers of. Its filters and its range of 80 dB keep a
  weak station readable next to a strong neighbour, and with a GPSDO it is on
  frequency for good.

TailChaser uses both for the same thing, one narrow FM channel. The
difference is in what the radio can stand, not in what the program does.

Not tested on the real thing yet: both are written from the tools' source
and tested against a stand-in that gives the same samples. The receive chain
itself — squelch, tone, level, timing — is tested with those.

## The admin portal and the API

`http://<the node>:8080/admin` — on the same port as the status page.

| | |
|---|---|
| **Log in** | one user, `admin`. On a new node the password is `admin`; the first login has to change it before anything else opens, and that first login works from a private address only (the local network, a VPN). |
| **Configuration** | the node's configuration file in the browser. *Check and save* lets the program itself check it first (the same check as `-t`); what it refuses is not written, and the file before is kept. |
| **Restart** | at the next quiet moment — that is when a saved configuration takes effect. |
| **Block receiver / transmitter** | the receiver: nothing it hears is repeated or sent to the talkgroup. The transmitter: it is not keyed, whatever comes in. A block stays, also over a restart, until it is released. |
| **Levels** | the input level, measured: you talk on the node's frequency for half a minute and the sound card's input gain is set from what was heard. The output level, by hand: the transmit level in dB and the sound card's output, on the air as you change them, and a button for a test transmission. See [Tuning](#tuning). |
| **API keys** | for other programs and devices. `read` keys see the status, `control` keys can also block. A key is shown once; only its hash is kept. |
| **Tailscale, SSH keys, This box** | on the ready-made image, or after `sudo make install-system`: see below. |

The API, for a display, a knob on the desk, a script:

```sh
curl -H "Authorization: Bearer KEY" http://node:8080/api/v1/status      # everything the status page shows
curl -H "Authorization: Bearer KEY" http://node:8080/api/v1/block       # {"rx":false,"tx":false}
curl -H "Authorization: Bearer KEY" -d "tx=1" http://node:8080/api/v1/block          # block the transmitter
curl -H "Authorization: Bearer KEY" -d '{"rx":true}' http://node:8080/api/v1/block   # ...JSON works too
```

The whole of it — fields, errors, what a microcontroller needs — is in
[docs/API.md](docs/API.md). `X-API-Key: KEY` is accepted as well. `rx` and `tx` are `1`/`0` or
`true`/`false`; what is not named stays as it is; the answer is the state
after the call.

**A split repeater has one address: the transmit site.** It fetches its
receive site's status and passes it on as `"remote_receiver"` in its own
(`[receiver] status_port`), and blocking the receiver there blocks what comes
from the receive site. So the API is spoken to a transmitter, a duplex or a
simplex node — never to a receiver.

It is plain HTTP: keep it on the local network or a VPN, or put a TLS proxy in
front of it. `[status] admin = false` turns portal and API off; the state
(password hash, key hashes, blocks) is in `/var/lib/tailchaser/admin-<role>.conf`
— delete that file to start again from `admin` / `admin`. For the portal to
save the configuration the service has to be allowed to write that one file;
`bootstrap.sh` sets that up.

### The box itself: Tailscale, SSH keys, reboot

On [the ready-made image](#the-ready-made-image) the admin portal has three
more cards. They are the same before the setup and after it, in every one of
the five programs.

| | |
|---|---|
| **Tailscale** | puts the box on your tailnet, so the status page, the admin portal and SSH are reachable from anywhere without opening a port at the site. *Join with a login link* shows a link (`https://login.tailscale.com/...`): open it on any computer or phone and log in to Tailscale there. The card follows along and then shows the state, the box's name and its address on the tailnet. The link is good for a quarter of an hour; *Cancel* takes it back. *Leave the tailnet* logs out and switches Tailscale off again. |
| | **With an auth key** instead, for a box you cannot sit next to a browser for: make the key in the Tailscale admin console (Settings → Keys), paste it, *Join with the key*. The key is used once: it is not kept, not logged and never shown again. |
| | **Tailscale SSH** (a tick box at the join, off by default): `ssh sysop@<name>` works from your tailnet without adding an SSH key on the box. Tailscale checks who it is; who may log in, and as which user, is set in your tailnet's access rules (the `ssh` section). Without the tick box SSH over the tailnet is the ordinary SSH server, with the keys below. |
| **SSH keys** | who may log in over SSH as the login user (`sysop` on the image). Paste a public key (`ssh-ed25519 AAAA… you@computer`; also ECDSA, and RSA of 3072 bits or more) to add it; keys are listed with their fingerprint and removed with a button. The first key switches the SSH server on. Nothing here ever switches it off. |
| **This box** | *Reboot* restarts the whole box. *Set up again* brings the first setup back (it asks for the admin password). |

The first password, `admin`, opens none of this: it has to be changed first.

**How it is done.** The programs run as the user `tailchaser`, which may do
none of the above. One small program does it as root:
`/usr/local/lib/tailchaser/tailchaser-helper`. A sudo rule
(`/etc/sudoers.d/tailchaser`) lets `tailchaser` run that one file and nothing
else, and the helper checks every argument itself: a role is one of the five,
a key has to be a whole public key, a configuration is checked by the program
it is for before it is written. The auth key reaches it on its standard
input, never on a command line. The wait for a login with a link is a
systemd unit of its own (`tailchaser-tailscale-login`), not the admin
portal's: the portal stays free and only asks how far it is.

**On a node that was installed with `bootstrap.sh`** the cards are not there
until you ask for them:

```sh
sudo make install-system               # SSH keys are for the user who ran sudo
sudo make install-system SSH_USER=pi   # ...or for this one
sudo systemctl daemon-reload && sudo systemctl restart tailchaser-<role>
```

That installs the helper, the sudo rule and `tailchaser-setup`, and lets the
five units run sudo (a drop-in with `NoNewPrivileges=no`; the rest of their
sandbox stays). Tailscale itself is not installed by this: see
[tailscale.com/download](https://tailscale.com/download). Nothing changes on
a node where you do not run it.

## Tuning

Three signals put something on the air on request, each in a quiet moment:

| Signal | Sends | Command |
|---|---|---|
| `USR1` | test tones: 1000 Hz, then 700 + 1900 Hz — receiver and talkgroup are muted meanwhile | `sudo systemctl kill -s USR1 tailchaser-<role>` |
| `USR2` | the next spoken announcement, now | `sudo systemctl kill -s USR2 tailchaser-<role>` |
| `RTMIN+1` | this repeater's call in fast Morse, as other repeaters send it ("ORA") | `sudo systemctl kill -s RTMIN+1 tailchaser-<role>` |

- **A test transmission**: `sudo systemctl kill -s USR1 tailchaser-<role>` sends
  1000 Hz and then a two-tone (700 + 1900 Hz) for `[tx] test_s` seconds at
  `test_level_db`, without the network — for a deviation meter, or for
  `tools/sdrmon.py`, which listens to your repeater and to others on an
  OpenWebRX receiver and compares level and frequency response.
- **Deviation — the output level** is set by hand, in the admin portal under
  *Levels*, against a receiver or an SDR next to you (by ear, with a deviation
  meter, or with `tools/devcal.py`, which says how many dB to change):
  - **Transmit level** (`[tx] level_db`, 0) is the one to tune with. It is a
    gain in dB on everything that is transmitted, after the limiter: exact,
    and the same on every sound card.
  - **Sound card output** (`[audio] playback_pct`, 77) is the coarse one, for
    when the transmit level would end up beyond −12 or +6 dB. On a WM8960 it
    is the "Headphone" level; on a TLV320AIC3204 100 is 0 dB and every step
    down is 0.5 dB.
  - **Line-out driver** (`[audio] line_gain_db`, 0; TLV320AIC3204 only), for a
    radio that needs more drive than `playback_pct` 100 gives: -6 to +12 dB,
    set at the start. On ON0OST-S (SA818Pro on 2 m, wide, filters off) +2 dB
    gave 1.4 kHz for a 1 kHz tone at full level and 2.1 kHz peaks on the
    two-tone, clean; above that the module's own limiter flattens the peaks.
  - A change is on the air at once, without a restart, and it is saved in the
    configuration. *Test transmission* sends the test tones (it transmits:
    the page asks first). The SA818's `volume` and `[tx] limit_db` are as
    before.
- **Receive level — the input level** is measured, in the admin portal under
  *Levels*. Transmit on the node's input frequency, FM, without CTCSS or other
  tones, and talk for half a minute in a normal voice. The box records what
  comes from the sound card, and sets the sound card's input gain
  (`[audio] capture_pct`) from it:
  - speech is brought to **−24 dBFS** (RMS over the parts with a voice in
    them), and no peak may come above **−9 dBFS**. That leaves room for a
    station that deviates twice as much, and it is 60 dB above the noise of a
    16-bit sound card. How loud a station sounds is not set here: that is the
    normaliser's work (`normalize_target_db`, −20 dBFS), after it.
  - The page shows what was measured: the speech level, the highest peak,
    clipping, how many seconds of voice there were, and the gain before and
    after. Closer than 1.5 dB is left as it is.
  - A measurement **without a voice is refused** and changes nothing: silence
    (the squelch stayed closed, no cable), or only noise or a carrier.
  - After **clipping** the true level is not known. The gain goes down by at
    least 10 dB and the page asks to measure again.
  - It does not wait for the squelch: it finds the voice itself. So it also
    works where the squelch needs a tone, as long as audio comes out of the
    radio. A tone under the speech does not spoil it.
  - **Nothing is transmitted meanwhile**, and what is said does not go to the
    talkgroup: receiver and transmitter are held for those 30 seconds. It
    does not start while somebody is on the air.
  - On a WM8960 the gain is the "Capture" level (0.75 dB a step); on a
    TLV320AIC3204 it is the microphone amplifier, 0 to 33 dB. Another sound
    card is not set by TailChaser: the page then says how many dB to change
    with `alsamixer`.
  - Everything the receiver is judged by in dBFS moves with a change, by the
    same dB, and is saved with it: `[gate] min_level_db`, `[ctcss]
    min_level_db`, and the noise signal meter's `[siglev] noise_open_db` and
    `noise_full_db`. A weak station that was heard before is heard after.
  - **And by itself** (`[audio] capture_auto`, on): when the input clips at
    the sound card on 3 of the last 10 overs, the gain goes 2 dB down,
    between overs, at most every 10 minutes, and is saved, with the levels
    above. A clipped over is squashed flat, and its noise and flutter come up
    between the words. An over counts only when its speech was loud too
    (-20 dBFS or more): a few samples at full scale under quiet speech are
    clicks or the squelch tail's burst, and a lower input would only make the
    speech quieter. It only goes down: turning up is the measurement's
    work. The log says each step; at the bottom of the gain's range it says
    to turn the receiver's audio down. Not with `capture_pct = keep`.
- **The gate**: run `mode = monitor` for a day and read the status page. The
  detector settings and what they trade off are in
  [docs/DETECTION.md](docs/DETECTION.md); `make tools` builds `vadtest`,
  `gatetest`, `dtmftest` and `agctest` to try settings on recordings.

## Building and testing

```sh
make                  # all five, on the Pi
make NOGPIO=1         # on a desktop: no libgpiod, file audio only
make NOGPIO=1 check   # everything that needs no hardware (python3 + openssl), ~3 min
```

`make NOGPIO=1 tools` also builds `mixertest`: `./mixertest hw:0` says which
codec the sound card is and what the levels are in dB, `./mixertest hw:0 77 50`
sets it as a starting TailChaser would.

`make check` runs the real programs with WAV files as squelch openings and a
recording as the transmitter, against stand-ins for the reflector, the SA818
and the repeater: the gate and DTMF decoder on generated audio, the normaliser
across a 34 dB range of input levels, the spoken announcements (made against
a stand-in for the voice service, played in a quiet moment and under a station), the advice to a
station on the input (clipping, too low with its callsign from its data frame, once in ten minutes,
on a split repeater; the deviation an SDR on USB measures and the width on a web SDR's waterfall), the tone squelch (the right tone, the
neighbouring ones, none, noise — and a receiver with nothing but audio), the reflector protocol (certificates,
encrypted audio, protocol 2 fallback, renewal), the RemoteTrx link, a split
repeater (receiver + transmitter) and the duplex repeater end to end, and the
SvxLink migration script, the levels in the admin portal (the input level
measured on a voice at the right level, a weak one, a clipping one, noise and
silence; the output level changed on the air), and the first setup of the ready-made image with
Tailscale and the SSH keys (the real helper, with stand-ins for `systemctl`
and `tailscale`). `make interop REFLECTOR_IMAGE=<image>` puts two nodes
through a real svxreflector in Docker. `make systemtest` rehearses the setup
under systemd in a container (Docker, about five minutes): the real units,
the real sudo rule, a program that does not come up and one that does.

## Layout

```
src/bin/*.c        one-line main()s: the five programs (src/role.c says what
                   each has) and tailchaser-setup
src/main.c         start-up, the poll loop
src/engine.c       the node logic for all roles, the voter
src/gate.c vad.c dtmf.c      the squelch gate, voice detector, DTMF decoder
src/audioproc.c    normaliser, de-emphasis, the voice band, transmit shaper
src/ctcss.c        tone squelch in software
src/reflector.c refmsg.c refcrypto.c tls.c pki.c srv.c   SvxReflector client
src/nettrx.c       RemoteTrx server (receiver)     src/netrx.c   its client (transmitter)
src/audio.c mixer.c sa818.c serial_worker.c gpio*.c      the hardware
src/sdr.c sdr_kiwi.inc sdr_uber.inc   the web SDR client: OpenWebRX, KiwiSDR / Web-888, UberSDR
src/status.c       status page, the HTTP server
src/monitor.c      listening in: the audio over a websocket
src/advice.c       advice to a station on the input: what is measured, and the verdict
src/subaudio.c     the data frame under the transmit audio (docs/SUBAUDIO.md), and the
                   receiver for a station's own frame (docs/SUBAUDIO-INPUT.md)
src/sdr_local.inc  an SDR on the USB port: RTL-SDR, HydraSDR RFOne (the FM receiver)
src/admin.c admin.html   the admin portal and the API
src/level.c        the input level: what is measured, and what the gain is set for
src/system.c       the box itself for the admin portal: the call to the root
                   helper, what the setup asks, the tailchaser-setup program
system/sudoers     the one sudo rule, for tools/tailchaser-helper
system/overlays/   the device tree overlay for the TI TLV320AIC3204 audio module
image/             build.sh, customize.sh: the ready-made SD card image
config/            one example per program
systemd/           one unit per program
tools/             offline test tools, migration scripts, sdrmon.py (web SDR
                   comparison), devcal.py (deviation in Hz from a web SDR),
                   sdrlag.py (how far behind a web SDR is),
                   tailchaser-announce (the spoken announcements, and the
                   voice clips of [advice]),
                   tailchaser-helper (what the admin portal does as root),
                   subaudiotest (the data frame: a self-test, a receiver, and
                   `make`: a station's transmission as a WAV to feed to a node),
                   mixertest (the sound card's mixer, as TailChaser sets it)
docs/              DETECTION.md (how the gate decides), API.md, SUBAUDIO.md
                   (the data frame under the voice), SUBAUDIO-INPUT.md (the
                   frame a user's radio sends), SUBAUDIO-INPUT-IMPLEMENTATION.md
                   (how the node reads it, and what was measured),
                   SUBAUDIO-INPUT-RT950.md (sending it from a Radtel RT-950
                   Pro on Ferrite: what it takes), the logo
tests/             the hardware-free test suites
```

## License

TailChaser is free software: you can use it, change it and pass it on under
the **GNU General Public License, version 3 or later** ([LICENSE](LICENSE)).
In short: anyone may work on it and run it; whoever distributes it, changed or
not, ships the source with it under the same license and keeps the names of
those who made it — the authors and participants are in [AUTHORS](AUTHORS).
There is no warranty.

Website: [TailChaser.app](https://tailchaser.app)
