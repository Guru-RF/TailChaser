# A station's data frame: how TailChaser reads it

[SUBAUDIO-INPUT.md](SUBAUDIO-INPUT.md) is the format: a user's radio sends its callsign,
its type, its firmware and its power under its own voice. This document is how
TailChaser reads that frame, where the code is, what it costs, how it was tested and
what was measured. It is for whoever works on the program or puts a node on the air
with it.

**Status.** An implementation to test with. Everything below was done with files and
the real programs in bench mode. No radio sends the frame yet, and nothing was received
from the air.

## Switching it on

    [subaudio]
    input = true        # false as it comes

| program | what `input = true` does |
|---|---|
| `tailchaser-duplex`, `tailchaser-simplex` | reads the frame on the receiver; takes it off the audio that goes on |
| `tailchaser-receiver`, `tailchaser-sdrreceiver` | the same; the audio goes to the repeater without it, and the link tells the repeater what the frame said |
| `tailchaser-transmitter` | has no receiver of its own. It shows and names the station its receivers tell it of, whatever this key is; `input = true` here only takes everything below 300 Hz off their audio as well |

It does not need `[subaudio] enabled`, the node's own frame, and that one does not need
it. The sample rate has to be 8000, 16000, 32000 or 48000 (16000 is what every node
runs at); `-t` says so for another.

At the start the log says:

    subaudio: listening for a station's own data frame under its voice; it is not sent on (docs/SUBAUDIO-INPUT.md)

## Where it sits

    sound card ──► engine_on_frame()                         main loop thread, every 20 ms
                     │
                     ├─► station_listen() ─► subaudio_dec_run()      the frame is read HERE
                     │
                     ├─► tone squelch, de-emphasis, listening in
                     └─► the gate ─► rx_over_audio()
                                       │
                                       ├─► subaudio_clear_run()      the frame stops HERE
                                       ├─► normaliser
                                       └─► the repeater a receiver serves, the talkgroup,
                                           the transmitter

- **The receiver** (`subaudio_dec_t` in `src/subaudio.c`) gets every frame of 320
  samples as the sound card gave it: before the software tone squelch (which may
  filter below 300 Hz), before the de-emphasis and before the gate. It runs all the
  time, squelch open or not, so that a frame is whole when the squelch opened late.
- **It runs on the main loop's thread**, in `engine_on_frame()`. There is no thread of
  its own, no queue and no lock.
- **A frame is taken** when it ends while the squelch is open, an over is going on or
  the gate is still busy with one. A frame that ends with the squelch closed is noise
  that happened to pass, or a station the tone squelch keeps out: it is dropped with a
  line at debug level. A node's frame (version 0) on the input is dropped the same way.
- **A simplex node is deaf while it transmits.** The receiver is not fed then, and
  starts afresh after it.
- **What it knows of the station lasts for one squelch opening.** When the gate reports
  the opening (`sink_report()`), the station goes into the history with it and is
  forgotten. The next opening is another station until it says who it is.

### The receiver itself

It is the receiver of SUBAUDIO.md "Receiving it", made to run on audio as it comes:

1. Each sample times `e^(−j 2π 280 t)`, from a table of 7 turns of the carrier.
2. Three running sums over 32 samples, kept every 32nd sample: 500 values a second, 16
   to a symbol. Three sums have what lies a multiple of 500 Hz away (a voice at 780 Hz
   for one) more than 80 dB down in the 39 Hz that are kept. Whole numbers, no rounding.
3. The transmitter's pulse over those values: 193 taps, 12 symbols.
4. Each value times the conjugate of the one a symbol before: the turn.
5. At every value, the 16 turns that end there against the sync word. Where they fit
   better than 0.70 (1 is a clean signal, noise gives 0.25), and best within a symbol,
   a frame may begin.
6. Twelve symbols later the header's Golay word says the version, and with it how many
   words follow. After the last one: the words, the CRC, and the frame is out.

Up to eight such places are followed at once. A voice between two frames looks like a
sync word now and then, and what follows it passes for a header one time in two (the
Golay code takes 57 % of all 24-bit words). With too few places a real frame found
them all taken; that was seen in the first measurements and is why there are eight,
and why the worst one makes room for a better one.

A frame is out within 25 ms after its last pulse has ended.

### What it costs

Measured with `subaudiotest bench`: ten minutes of a station (voice, a tone, noise, 110
frames) through the receiver, 20 ms at a time.

| | for 20 ms of audio | of one core |
|---|---|---|
| a desktop (Intel Core Ultra 7 265), measured | 1.7 µs | 0.009 % |
| a Raspberry Pi Zero 2, **not measured**, from the count below | 30 to 60 µs | 0.15 to 0.3 % |

The count for 20 ms: 320 samples times two multiplications and six additions, and ten
values times 193 taps in two halves and 16 turns for the sync word: some 12 000
operations, 600 000 a second. Memory: about 40 kB for the receiver, 16 kB for the table
of Golay words. Run `./subaudiotest bench` on the Pi to replace the guess.

The high-pass that takes the frame off is five biquads on the audio of an over: the
same filter a node with `[subaudio] enabled` already runs on what it transmits.

## The frame is not sent on

With `input = true` the audio of every over passes `subaudio_clear_run()` in
`rx_over_audio()`, before the normaliser: the tenth-order high-pass of SUBAUDIO.md, 40 dB
down at 300 Hz and below. That one buffer is what then goes to the repeater a receiver
serves, to the talkgroup and to the transmitter, so none of the three gets the frame.

A node with `[subaudio] enabled` runs the same high-pass again on everything it
transmits, before its limiter. So there are three cases:

| `input` | `enabled` | a station's frame on the transmitter | on the talkgroup |
|---|---|---|---|
| false | false | **goes out again**, at the level it came in | goes there too |
| false | true | taken off by the transmit high-pass | goes there |
| true | either | taken off | taken off |

Measured on `tailchaser-duplex` (`tests/subaudio_input.py`), the frame at -30 dBFS under
a voice on the input:

| | 262 to 298 Hz on the transmitter | station's frames a receiver finds there |
|---|---|---|
| `input = false`, `enabled = false` | -30.7 dBFS | 2 of 2 |
| `input = true` | -73.2 dBFS, 42 dB less | none |
| `input = true`, `enabled = true` | the repeater's own frame | none; the repeater's own, no bit wrong |

The voice was as loud in both (-22.4 against -22.7 dBFS in 400 to 3000 Hz). What it
costs the voice is what SUBAUDIO.md says of the transmit side: about 10 dB in 300 to
340 Hz, nothing from 400 Hz up. A CTCSS tone that the radio let through goes with it.

## What the node says

**The log**, one line per over, when the first frame of a squelch opening is in or when
a later one says something else:

    rx: station ON4XXX — PortaRF, firmware 1.2.3, 5 W (its data frame, at -30 dBFS, 0 bits put right)
    rx: station ON6URE/P — 0.5 W (its data frame, at -36 dBFS, 0 bits put right)
    rx: station DL1ABC — radio type 240, firmware 0.9.0 (its data frame, at -31 dBFS, 2 bits put right)

A station that says where it is gets one more line per over, when its first position is
in (always five decimals; a later position in the same over is not logged again):

    rx: station ON4XXX at 51.21944 N, 2.89721 E (its data frame, at -30 dBFS, 0 bits put right)

The level is the RMS of the data at the sound card, so it also says how much of
260 to 300 Hz the node's radio lets through. Tests and tools may read these lines;
grep `tests/` before changing them.

**The status** (`/status.json`, `/api/v1/status`; [API.md](API.md)):

    "station": {"decode": true, "call": "ON4XXX", "radio": "PortaRF", "type": 1,
                "firmware": "1.2.3", "power_w": 5, "frames": 2, "level_db": -30.0,
                "total_frames": 17}

- `decode`: `[subaudio] input` is on and the receiver runs.
- `call`: `""` when nobody is on the input, or the station has sent no frame yet.
- `radio`: the name of the type; `""` for a type without a name, with its number in
  `type`.
- `power_w`: in watts, 0 when it is not said.
- `frames`: frames taken in this squelch opening, of both kinds. `total_frames`: since
  the start.
- `position`: only there when the station said where it is, in this squelch opening:

      "position": {"lat": 51.21944, "lon": 2.89721, "ambiguity": 0, "heard": 1773490014}

  `lat` and `lon` are degrees, north and east positive, five decimals. `ambiguity` is
  the byte of the frame, 0 to 4. `heard` is the time the last position frame came in,
  in seconds since 1970 like `t` in the history. The history has the same object in its
  `station`. This is all an APRS report needs later: the callsign, the degrees and the
  time. Nothing makes such a report now.

And in the last squelch openings, only for one that had a frame:

    "history": [{"t": 1773490017, "ms": 14000, "pass": "speech", ..., "sent": true,
                 "station": {"call": "ON4XXX", "radio": "PortaRF", "type": 1,
                             "firmware": "1.2.3", "power_w": 5, "frames": 2, "level_db": -30.0}}]

On a node with receivers elsewhere, `station` is what the receiver that has the over
heard; when that one heard no frame, what the receiver in the box heard, and then any
other receiver that hears the station too. `decode` is true there from the first frame a
receiver tells of. A transmit site also passes its receive site's whole status on as
`remote_receiver`, as before.

**The status page** (`/`) shows it in two places. The Receiver card has the station in
front of its line while it talks: `ON4XXX — PortaRF fw 1.2.3, 5 W · level -21 dBFS …`.
"Heard on the radio" has a column Station, with the same words for every over that had
a frame and a dash for the others. A position follows the station in both places, as a
link: `51.21944 N, 2.89721 E`, to `https://www.openstreetmap.org/?mlat=…&mlon=…`, in a
new tab. With an ambiguity it shows fewer decimals (3, 2, 1, 0) and the map starts
further out. The page itself loads nothing from outside: no map, no script, no image.
Only a click on the link leaves the node, from the browser of whoever clicks.

**The repeater's own frame.** With `[subaudio] enabled` as well, a repeater
(`tailchaser-duplex`, `tailchaser-transmitter`) puts the station's callsign in its
frames as the station that is heard (`C`), from the first frame that begins after it is
known, and in the tail. A station that sends no frame is not named, as before. The
flags do not change: `P`, and `X` when it clipped.

## Over the link to a repeater

A `tailchaser-receiver` or `-sdrreceiver` talks to its repeater in SvxLink's RemoteTrx
protocol. That protocol has a place for this: since version 2.8 the squelch message
ends in a line of text about the squelch, 128 bytes ("activity info"), which TailChaser
sent empty. The receiver now puts the station there:

    tailchaser:station call=ON4XXX mw=5000 type=1 fw=1.2.3 frames=2 level=-30.0

- **The position** is two more words at the end of the same line, ` lat=51.21944
  lon=2.89721`, and ` amb=2` when the operator took something off. The longest line
  there can be is 126 of the 127 characters. The repeater takes the time it learned the
  position as `heard`. A repeater from before this skips the words it does not know
  and works as it did (tried with the program of commit 7ffc256: the station is learned,
  the position is not, nothing is logged as wrong). A receiver from before this drops
  the position frame itself, as a kind it does not know.
- **When.** With the squelch message that opens the over, when the frame was already in;
  else the receiver sends the squelch message again, still "open", as soon as a frame
  is in, and again when a later frame changes the line. That is once every 5.5 s at
  most. Nothing is sent while the repeater has muted the receiver.
- **The repeater's side** (`netrx.c`) reads the line from every squelch message, tells
  the engine when it has changed (`engine_remote_station()`), and forgets it when that
  receiver's squelch opens again. The engine logs `rx: station ON4XXX — PortaRF, firmware
  1.2.3, 5 W (its data frame, heard by the receiver at -30 dBFS)`, once per over.
- **What comes over the link is not trusted more than the frame was.** The callsign is
  brought to the 40 characters of the alphabet, the numbers to their ranges, and a word
  the repeater does not know is skipped.

**Old and new together.** No message is new and none has changed its length, so nothing
has to be agreed:

| receiver | repeater | what happens |
|---|---|---|
| new | new, link at 2.8 | the repeater learns the station |
| new | TailChaser before this (commit c83a89d) | it reads the first six bytes of the squelch message as it always did, and takes a second "open" as no change. Tried with the old program: one over, repeated whole, the link stayed up, no warning in either log |
| TailChaser before this | new | the line is empty: nothing is learned. Tried the same way, with the same result |
| new | either, link at 2.7 (`[uplink] proto_minor = 7`) | the squelch message of 2.7 has no line: the receiver sends none, and no second "open" either. In `make check` |

A receiver that serves a stock SvxLink repeater is not what this is for, and it was not
tried.

**The reflector** gets nothing new.

## The code

| | |
|---|---|
| `src/subaudio.h`, `src/subaudio.c` | `subaudio_station_t` (with the position: `has_pos`, `lat`, `lon`, `ambiguity`), `subaudio_station_wire()`, `subaudio_position_wire()` and the branches in `subaudio_frame()` that make a frame of version 1; `subaudio_degrees_pack()`; `subaudio_power_pack()`, `subaudio_type_name()`, `subaudio_station_text()`; the receiver `subaudio_dec_*` |
| `src/engine.c` | `station_listen()` (the tap, the log lines, the position kept next to what kind 0 said), `station_status()`, the high-pass in `rx_over_audio()`, the history in `sink_report()` and `remote_over_done()`, the callsign in `sa_heard()`, `engine_remote_station()` and `station_now()` for receivers elsewhere |
| `src/status.h`, `src/status.c` | `status_station_t`, the two places in the JSON (`js_position()`), and the status page (`stn()` and `pos()` in its script) |
| `src/nettrx.c`, `src/netrx.c` | `nettrx_station()` on the receiver, the `station` sink on the repeater: the line of text in the squelch message |
| `src/config.c`, `src/config.h` | `[subaudio] input` |
| `tools/subaudiotest.c` | below |
| `tests/subaudio_input.py` | below |

A new radio type is a line in the table of SUBAUDIO-INPUT.md, a `SUBAUDIO_TYPE_*` in
`subaudio.h` and a name in `subaudio_type_name()`.

## The tool

    ./subaudiotest make st.wav call=ON4XXX mw=5000 type=1 fw=1.2.3 secs=12 \
                   voice=speech.wav ctcss=88.5 ctcssdb=-20 noise=-45

makes a station's transmission as a node's receiver gives it, 16 kHz: the speech
(through the high-pass every transmitter of the format has), the frames from 300 ms on,
a CTCSS tone, white noise. `speaker=1` puts a fourth-order 300 Hz high-pass over all of
it, as a radio's speaker output has; `rawvoice=1` leaves the voice in 260 to 300 Hz;
`voicedb=-16` makes up a talker when there is no file; without `type` and `fw` it is
the short frame. With `lat=51.21944 lon=2.89722` every second frame is the position
(`amb=2` for an ambiguity). Feed it to a node:

    [audio]
    alsa_device = file:pause:2000,st.wav,pause:5000

- `./subaudiotest listen st.wav` reads a file with the program's own receiver, one line a
  frame, with the level and how well the sync word fitted.
- `./subaudiotest decode tx.wav` does it with the receiver that was written from the
  documents. It now knows a station's frame too (`kind=station`, and `kind=position
  call=… lat=… lon=… ambiguity=…`). It is how the tests look for one on a recording of
  the transmitter.
- `./subaudiotest band tx.wav 262 298 3 12` says how much lies in a band, in dBFS.
- `./subaudiotest measure` makes the tables below; `./subaudiotest bench` the cost.

## The tests

`make NOGPIO=1 check` runs both.

**`subaudiotest selftest`** (from `tests/subaudio.py`), on top of what it did:

- the power byte, also for a power no byte says exactly;
- the four frames of SUBAUDIO-INPUT.md, symbol for symbol, against the encoder in C;
  they were made by an encoder in Python written from the documents, which first gave
  the four frames of SUBAUDIO.md;
- the station in words (`PortaRF, firmware 1.2.3, 5 W`);
- those four frames as audio at -45 and -20 dBFS, through the program's receiver and
  through the one from the documents: the same frames by both, no bit wrong, the level
  right within 1 dB;
- a node's frame through the program's receiver: told from a station's;
- the position: degrees as 24 bits and back, with the ends; the three position frames of
  SUBAUDIO-INPUT.md, symbol for symbol; 24 s of "who, where, who, where" through both
  receivers, with the first position in at 10.98 s; a frame that says 0 N 0 E is not
  taken; the position in the line of text for the link, its longest form, and a
  position out of range;
- 20 frames under a talker, next to a 254.1 Hz tone 12 dB over the data, noise 10 dB
  under it, after a 300 Hz high-pass: 18 at least, none wrong (it takes 20);
- a talker and a tone with no frame: none found;
- a station's frame at -20 dBFS through the high-pass: 43 dB less in 262 to 298 Hz, and
  neither receiver finds a frame.

**`tests/subaudio_input.py`** runs the real programs in bench mode, nine at a time,
about 40 s:

| scenario | checks |
|---|---|
| `tailchaser-duplex`, `enabled` and `input`: a PortaRF of 5 W for 14 s with a 131.8 Hz tone, then a station with no frame | one log line; `station` in the status while it talks, empty before the first frame and after the over; the history with the station, and without one for the second over; on the transmitter only the repeater's own frames, no bit wrong, naming `ON4XXX` from the second frame on and in the tail, and nobody in the second over |
| two `tailchaser-duplex`, `input` on and everything off, the same over | off: the station's frame is on the transmitter (the tool reads it there) and the node says nothing; on: no frame there, 42 dB less in 262 to 298 Hz, the voice as loud, the station known |
| `tailchaser-simplex`: the short frame after a speaker high-pass, noise 12 dB under it | the log line `ON6URE/P — 0.5 W`, the history, and the over still reaches the talkgroup |
| `tailchaser-receiver`: a SmartSPOT of 25 W next to a 254.1 Hz tone 12 dB over the data | the log line, the status while it talks, the history |
| `tailchaser-receiver` and `tailchaser-transmitter`, the link at 2.8 | the receive site reads the frame; the transmit site has one log line (`heard by the receiver`), the station in its status while it talks and in its history, the Station column on its page, its own frames naming `ON4XXX` from the second one on, none of the station's frames on the air, and one over, not two |
| the same with the link at 2.7 | the over is repeated as before; the transmit site says nothing of the station; the receive site's own status has it |

In the first and the fifth the station also says where it is. Checked there: the log
line with the position, once; no `position` in the status before the second frame, then
the one that was sent with the time it was heard; the same in the history; the link to
the map in the page, and that the page loads nothing from outside; at the transmit site
the same, learned over the link. In the fourth the station says no position, and there
is none in the log, the status or the history.

## What was measured

`./subaudiotest measure`: 101 frames of 8 words (4.1 s each, 550 s of audio) for every
line, through the program's receiver. The data is at -30 dBFS. "Over the noise" is the
data against white noise in its own 39 Hz; the noise over the whole 8 kHz is 23 dB more
than that. Frames taken, of 101:

| the data over the noise | frames alone | under a talker at -16 dBFS | and a 254.1 Hz tone 12 dB over the data | and a radio's 300 Hz high-pass after all of it |
|---|---|---|---|---|
| 16 dB | 101 | 101 | 101 | 101 |
| 12 dB | 101 | 101 | 101 | 101 |
| 10 dB | 101 | 101 | 101 | 100 |
| 9 dB | 101 | 100 | 101 | 98 |
| 8 dB | 98 | 98 | 93 | 97 |
| 7 dB | 88 | 92 | 93 | 81 |
| 6 dB | 71 | 68 | 59 | 55 |
| 5 dB | 29 | 31 | 23 | 21 |
| 4 dB | 9 | 9 | 7 | 2 |
| 3 dB | 1 | 2 | 0 | 1 |

- **Not one frame was wrong** in any of these, or in anything else that was run: what
  the code and the CRC let through was what was sent.
- **The talker and the tone cost nothing** that can be told from the spread between two
  runs. The high-pass costs about 1 dB: it takes 4.4 dB of the data (heard at
  -34.4 dBFS) and tilts its band.
- **The level does not matter by itself.** Without noise, under the talker, all 101
  frames at every level from -20 to -60 dBFS.
- **A CTCSS tone.** 67.0, 88.5, 131.8, 250.3 and 254.1 Hz, each 12 dB and 24 dB over the
  data, with noise 12 dB under the data: 101 of 101 every time.
- **Hum and tones at the edge.** 250, 259, 300 and 301 Hz, level with the data and 10
  and 20 dB over it: 11 of 11 frames every time, no bit put right.
- **A transmitter that leaves its voice in the band**, against what the format asks, no
  noise, the made-up talker at -16 dBFS: 101 with the data at -20 dBFS, 88 at -30, none
  at -40. A recorded voice does much worse: see below.
- **Nothing where there is nothing.** 20 minutes of a talker with a 254.1 Hz tone and no
  frame: no frame. 20 minutes of noise at -20 dBFS: no frame.

The talker is a made-up one (a pulse train with a pitch that wanders around 125 Hz, two
formants, syllables). Its second harmonic sweeps through 250 to 300 Hz all the time,
which is what the band has to fear from a voice. It is no recording of a person.

### A recorded voice, and how steep the radio's high-pass must be

The made-up talker is kinder to the data than speech is. The same test was run again
with recorded speech: A is 156 s of the nodes' hourly announcements (a voice made by a
speech service, not a person at a microphone), B is 19 s of another recording. Each was
set to -16 dBFS over the parts where it talks, the level of a normal talker, and passed
the high-pass of a transmitter before the frame was added after it. No noise, the
8-word frame (callsign, power, type, firmware); 110 frames a case, A / B:

| the voice's high-pass | data -20 dBFS | -25 | -30 | -35 | -40 |
|---|---|---|---|---|---|
| as the format asks: 40 dB down at 300 Hz (TailChaser's own) | 110 / 110 | 110 / 110 | 110 / 110 | 110 / 110 | 110 / 110 |
| 300 Hz, 4th order | 110 / 110 | 109 / 108 | 84 / 94 | 21 / 44 | 1 / 23 |
| 300 Hz, 2nd order | 110 / 110 | 104 / 107 | 68 / 88 | 10 / 42 | 0 / 18 |
| none | 105 / 107 | 84 / 99 | 23 / 56 | 1 / 26 | 0 / 12 |

- **With the talker at -12 dBFS and no high-pass**, at -30 dBFS 2 / 30 frames were read.
- **Not one frame was wrong.** A frame the voice spoils is missed, not misread. Without
  the high-pass nearly every frame that was read had bits put right: it is close to the
  edge.
- **So:** a radio that keeps the voice out of the band as the format asks has 10 dB to
  spare at -30 dBFS. A radio with only a gentle 300 Hz high-pass, as radio chips have,
  loses one frame in seven to two in five at -30 dBFS, and one in twenty or fewer at
  -25. A radio with no high-pass at all needs the data at -20 dBFS, 10 dB over the
  format's level, and then a receiver without a 300 Hz high-pass of its own hears it as
  a hum.
- Not in this: noise, pre-emphasis, a microphone AGC, a real person at a real
  microphone. Made with `subaudiotest make ... voice=FILE rawvoice=1` on speech that was
  filtered beforehand, read with `subaudiotest listen`.

In the end-to-end tests the frame came in at -30 dBFS with noise at -50 and -40 dBFS
over the band, and at -36 dBFS after the speaker high-pass with noise 12 dB under it:
every frame, no bit put right.

## What does not work, and what was not tried

- **No real radio, no real receiver.** Nothing here went through an FM transmitter, a
  discriminator, a radio's audio filter or a sound card. The first thing to do on a node
  is to send it a frame and read `level_db`: it says what the node's radio leaves of
  280 Hz.
- **An SA818 as the receiver.** A field result from the operator of the test nodes, not
  a measurement of this work: on the SA818's output, with its three filters bypassed in
  software, 260 to 300 Hz passes without trouble (a whole day of it). In `[radio]` that
  is `filter_emphasis = 1`, `filter_highpass = 1`, `filter_lowpass = 1`: 0 means the
  filter is on, 1 that it is bypassed (`sa818_set_filter()`, `AT+SETFILTER`). The node
  then makes the de-emphasis itself (`[audio] deemphasis = true`) and, with `input =
  true`, takes the tone out of the audio. What the module leaves at 280 Hz with its
  high-pass on (the setting as it comes) is not known.
- **The position in noise** was not measured apart. The tables above are for the frame
  of 8 words (128 symbols); the position frame has 152.
- **Nothing is done with a position** but showing it. No APRS, no distance, no map of
  its own.
- **Noise as on the air.** Steady white noise only. No fading, no FM clicks near the
  threshold, no flutter, no two stations at once.
- **The cost on a Pi** is counted, not measured.
- **Several receivers and a vote.** The code takes the station from the receiver that
  has the over, then from the one in the box, then from any other that hears it. Only
  one receiver and one transmitter were run together; a vote between receivers that
  heard different frames was not.
- **The talkgroup's audio** was not decoded in the tests. It is the same buffer as the
  transmitter's, which was.
- **A web SDR** (`tailchaser-sdrreceiver`): not tried. One that cuts off at 300 Hz
  gives nothing to read.
- **A short over.** A frame needs 4.8 s of carrier, the short one 4.0 s. A shorter over
  is in the history without a station.
- **Two frames that differ in one opening** (the power was changed): each is logged; the
  history keeps the last one.
- **An opening the gate blocks** (no voice): a frame under it is still logged and still
  in the history, with `pass` as `blocked`.
- **A node's frame on the input** (version 0: another repeater, a hotspot or a SmartSPOT
  on the frequency) is read and dropped, on purpose. It says who that node is, not who
  the station is. A line at debug level is all there is.
- **The frames of 10 and 12 words**: taken, and the bytes to come are not shown.
