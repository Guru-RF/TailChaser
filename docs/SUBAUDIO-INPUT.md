# Data under the voice, from the station

[docs/SUBAUDIO.md](SUBAUDIO.md) describes the data frame a node sends under what it
transmits. This document is the other direction: a user's radio sends a frame under its
own voice while it talks into a repeater or a simplex node. The frame says who is
talking, what radio it is, which firmware it runs and how much power it sends. The node
reads it on its receiver and shows it.

It is written for the makers of such radios (a PortaRF, a SmartSPOT used as a radio) and
for anybody who builds a receiver. The signal is the one of SUBAUDIO.md, bit for bit: the
same 280 Hz, the same pulse, sync word, Golay code, interleaving, scrambling and CRC.
Only the header and the body are new. Read SUBAUDIO.md first; what is not said here is as
it is there.

**The station's frame is on the same 280 Hz as the node's frame, on purpose.** The two
never meet. A repeater hears stations on its input frequency and sends its own frame on
its output frequency. On a simplex frequency they share the channel but not the time:
whoever transmits does not listen. One modulator, one receiver and one filter serve
both directions, in the radio and in the node.

**Status.** Shown in software only (`tests/subaudio_input.py`, `tools/subaudiotest.c`).
No radio sends it yet, and no frame was received from the air. TailChaser reads it when
`[subaudio] input = true`; it is off as it comes. How TailChaser does it, and what was
measured, is in [SUBAUDIO-INPUT-IMPLEMENTATION.md](SUBAUDIO-INPUT-IMPLEMENTATION.md).
What is open is in [What is not known](#what-is-not-known).

## In short

| | |
|---|---|
| Signal | as SUBAUDIO.md: π/4-DQPSK, 31.25 symbols a second, 280 Hz, 260.5 to 299.5 Hz |
| Marking | header version 1; a node's frame is version 0 |
| Says | callsign; power; radio type; firmware. In a second frame, when the operator switched it on: where the station is |
| Frame | 4.10 s with all of it; 3.33 s with callsign and power only; 4.86 s for the position |
| Level | 80 Hz RMS deviation: 30 dB under the 2500 Hz of a full voice peak |
| When | the first frame 300 ms after the carrier is up, the next one a second after each ends, only while the operator talks. With a position: who, where, who, where |
| The node | reads it, logs it, shows it, and does not send it on |

## How a station's frame is told from a node's

The first two bits of the header are the version. A node's frame has version 0. A
station's frame has **version 1**.

SUBAUDIO.md says of the version: "a receiver drops a frame of a version it does not
know". So a receiver that was built for a node's frame drops a station's frame after the
header's one Golay word. It shows nothing wrong. The receiver of `tools/subaudiotest.c`
did exactly that before it learned version 1, and SmartSPOT has no receiver yet.

Version 1 also gives the other ten bits of the header back. In version 0 they are all
taken: mode, `T`, `R`, `C`, and the four flags. In version 1 they say what kind of frame
it is and how long it is, so that formats to come need no version of their own.

### The header of version 1: 12 bits

    v v  k k k  n n  f f f f f

| bits | |
|---|---|
| `vv` | version: `01` |
| `kkk` | kind: 0 is a station about itself. 1 is where it is. 2 to 7 are not given out yet. |
| `nn` | how many Golay words the body has: 0 is 6, 1 is 8, 2 is 10, 3 is 12 |
| `fffff` | for the kind to use. Kind 0 does not use them: sent as 0, not looked at. |

The header is one Golay word, sent as in version 0.

### The body of version 1

The body is always whole words, with nothing to fill: `N` words are `3·N/2` bytes, so 9,
12, 15 or 18 bytes. The last two bytes are the CRC, whatever the kind. What is before
them is the kind's.

The CRC is CRC-16/CCITT-FALSE as in SUBAUDIO.md. It is taken over two bytes that hold the
header (`0000vvkk knnfffff`, all twelve bits) and then the body up to the CRC.

A receiver can so check every frame of version 1, also one of a kind it does not know.
It then knows the frame was good and drops it.

## The station's frame: kind 0

| bytes | | in a frame of |
|---|---|---|
| 6 | the callsign of the station | 6, 8, 10, 12 words |
| 1 | the power of its transmitter | 6, 8, 10, 12 words |
| 1 | the type of the radio | 8, 10, 12 words |
| 2 | the firmware of the radio | 8, 10, 12 words |
| 3 or 6 | nothing yet: for fields to come | 10 words (3), 12 words (6) |
| 2 | CRC | always |

| the frame | bytes with the CRC | words N | header | symbols | seconds |
|---|---|---|---|---|---|
| callsign, power ("the short frame") | 9 | 6 | `0x400` | 104 | 3.33 |
| callsign, power, type, firmware ("the frame") | 12 | 8 | `0x420` | 128 | 4.10 |
| the same and 3 bytes to come | 15 | 10 | `0x440` | 152 | 4.86 |
| the same and 6 bytes to come | 18 | 12 | `0x460` | 176 | 5.63 |

A radio sends the frame of 8 words. The short one is for a radio that has no type number
and no firmware to speak of. The two long ones are not to be sent until their bytes have
a meaning. A receiver takes all four: it reads what it knows and leaves the rest.

**The callsign** is the operator's, as it is said on the air, in the 48 bits of
SUBAUDIO.md: nine characters to the base of 40. `ON4XXX`, `ON6URE/P` and `OR7F-9` fit.

**The power** is one byte, `e e m m m m m m`: `m` times `10^(e−2)` watts.

| `e` | one step is | says |
|---|---|---|
| 0 | 10 mW | 10 mW to 630 mW |
| 1 | 100 mW | 0.1 W to 6.3 W |
| 2 | 1 W | 1 W to 63 W |
| 3 | 10 W | 10 W to 630 W |

`m` = 0 is "not said", whatever `e` is. It is the power the transmitter is set to, at its
antenna socket, not what the antenna makes of it. When two values of `e` say the same
power, send the smaller one: 5 W is `0x72` (50 times 100 mW), 0.5 W is `0x32`, 25 W is
`0x99`, 100 W is `0xCA`. A receiver takes either. A power that no byte says exactly is
rounded to the nearest that the smallest fitting `e` says.

**The type of the radio** is a number from this table. 0 is "not said".

| number | radio | |
|---|---|---|
| 1 | PortaRF (Guru-RF) | its own firmware |
| 2 | SmartSPOT (Guru-RF) | its own firmware |
| 3 | Radtel RT-950 Pro running Ferrite | proposed: the first radio to try this with ([SUBAUDIO-INPUT-RT950.md](SUBAUDIO-INPUT-RT950.md)) |
| 4 to 239 | free | ask for one with an issue or a pull request on github.com/Guru-RF/TailChaser that adds a line here |
| 240 to 255 | experiments and home-made radios | never given out; a receiver shows the number |

**The numbers are provisional.** 1, 2 and 3 were written down here without asking the
makers, and no radio sends any of them yet. They may still change until one does.

A number stands for **a radio together with the firmware that sends the frame**, because
the firmware field has no room for a name. The same handheld on its maker's firmware and
on Ferrite are two numbers: "firmware 0.9.8" means nothing without knowing whose. The
same firmware on another radio is another number too, since it is another transmitter.
A number does not stand for one version of the firmware or one board revision: the
firmware field says the rest. A receiver shows number 3 as `RT-950 Pro (Ferrite)`.

**The firmware** is two bytes, `M M M M M  m m m m m  p p p p p p`: major 0 to 31, minor
0 to 31, patch 0 to 63. 1.2.3 is `0x0883`, 24.11.3 is `0xC2C3`. A number that does not
fit is sent as the largest that does. 0.0.0 is "not said".

**The bytes to come** have no meaning yet. A radio does not send the frames that have
them, and a receiver does not look at them.

### Frames to check an implementation against

As turns per symbol, as in SUBAUDIO.md: `0` is 00, `1` is 01, `2` is 10, `3` is 11. The
run-in and the sync word are the same 20 symbols in every frame.

`ON4XXX`, 5 W, PortaRF, firmware 1.2.3. Header `0x420`, as Golay `0x4200F6`. Body
`5B9C6458F000 72 01 0883 BD3F`. Words `5B92D2 C64B8D 58F4D1 000000 72082A 108A72 83B5CC
D3FED4`. 128 symbols:

    0303 1330112330120202
    233120131032012211322221120120100113211130200323123330221021013100211323331233200101233033202323221101122003

`ON6URE/P`, 0.5 W, the short frame. Header `0x400`, as Golay `0x40063B`. Body
`5B9E39556BC0 32 6D11`. Words `5B92D2 E395A1 556CD8 BC0AEA 326DB8 D11676`. 104 symbols:

    0303 1330112330120202
    233320012003003202020032113032203232213232210231031311002320222233331111203000023212

`OR7F-9`, 25 W, SmartSPOT, firmware 24.11.3. Header `0x420`. Body `5C376B968800 99 02 C2C3
1A4F`. 128 symbols:

    0303 1330112330120202
    233120131032120213113210021022202302033010013331003302300221223121200310313211232032322032011323332023201111

`DL1ABC`, power not said, type 240, firmware 0.9.0, and three bytes to come (`A5 5A 01`,
made up). Header `0x440`, as Golay `0x440BA2`. Body `19BC01DB8E00 00 F0 0240 A55A01 B244`.
152 symbols:

    0303 1330112330120202
    232320300122022122231200302222003313113201212132202010021220102031012130030131112120002200232322323202332231111311200303122213310000

All four were made by an encoder in Python that was written from the two documents
alone. It first gave the four frames of SUBAUDIO.md. `tools/subaudiotest.c` holds the
transmitter of `src/subaudio.c` to these four, and two receivers take them back.

## The station's position: kind 1

A radio that knows where it is can say so, in a frame of its own. **It does so only when
its operator has switched that on.** It is off as the radio comes. Whoever switches it
on should know who can see it: everybody who can receive the repeater's input, and
everybody who can open the status page of a node that reads it. A node shows it there,
on its own page, and passes it to nobody.

| bytes | |
|---|---|
| 6 | the callsign of the station, as in kind 0 |
| 3 | the latitude |
| 3 | the longitude |
| 1 | how much the operator took off the position |
| 2 | CRC |

| the frame | bytes with the CRC | words N | header | symbols | seconds |
|---|---|---|---|---|---|
| callsign, latitude, longitude ("the position") | 15 | 10 | `0x4C0` | 152 | 4.86 |

The header is version 1, kind 1, `nn` = 2 (ten words), and `fffff` = 0. Kind 1 does not
use the five `f` bits: sent as 0, not looked at. A receiver takes a frame of kind 1 only
with ten words; another length is a format to come, and it drops that.

**The callsign is in it again**, so that the frame stands alone. A node that missed the
frame of kind 0 still knows whose position this is.

**The latitude** is a 24-bit number with a sign (two's complement, the top byte first):
degrees = `v × 90 / 2^23`, north positive. One step is 1.2 m.

**The longitude** is the same with 180 for 90: degrees = `v × 180 / 2^23`, east positive.
One step is 2.4 m at the equator, 1.5 m at 51° north.

To make them: `v = round(degrees × 2^23 / 90)` and `round(degrees × 2^23 / 180)`, held
between -8388608 and 8388607. So 90° north goes out one step short, and 180° east as
180° west. A receiver that shows five decimals may show the last one of a longitude one
off: 2.89722 is sent as `0x020F6C` and comes back as 2.89721.

**Where the position comes from is the radio's business.** It may be the radio's own
GPS fix, a position from a phone paired with it, or a fixed position the operator set
in its menu: all three may go out, and the frame does not say which. A radio with no
position at all does not send kind 1; there is no value for "not known". Latitude 0
with longitude 0 is what a GPS receiver without a fix gives, so a receiver drops a
frame that says exactly that.

**The byte after them** says how much the operator took off the position before it was
sent, in its low three bits, the way APRS counts it:

| value | the position is given to | about |
|---|---|---|
| 0 | all the radio has | metres |
| 1 | a tenth of a minute | 185 m |
| 2 | a minute | 1.9 km |
| 3 | ten minutes | 19 km |
| 4 | a degree | 111 km |

The radio rounds latitude and longitude down to that before it packs them; the byte
only tells the receiver, so that it does not show digits that mean nothing, and so that
an APRS report made from it later can say the same. 5, 6 and 7 are read as 4. The top
five bits are for later: sent as 0, not looked at.

It is one byte and not a height, a speed or a course because the frame is already the
longest a radio sends, and because where the station is, and how exactly it wants that
known, is what a map needs first.

### Frames to check an implementation against

`ON4XXX` at 51.21944° N, 2.89722° E. Header `0x4C0`, as Golay `0x4C0878`. Body
`5B9C6458F000 48D86E 020F6C 00 133D`. Words `5B92D2 C64B8D 58F4D1 000000 48DA5B 86E94E
0206CD F6CE97 0018EB 33D2CC`. 152 symbols:

    0303 1330112330120202
    230320333000013020313201312222013333103300133222003310102301000212200131332121031322001110310102003102223221320123033331202330012202

`ON6URE/P` at 33.92490° S, 18.42410° E, given to a minute (2). Body `5B9E39556BC0 CFC052
0D1A01 02 47D5`. 152 symbols:

    0303 1330112330120202
    230320333000000020312310312232113031010131130113231302013200120212212303201120000133120110000032202113331311320230333232202222110011

`OR7F-9` at 40.71280° N, 74.00600° W. Body `5C376B968800 39E714 CB5F9E 00 43D7`. 152
symbols:

    0303 1330112330120202
    230320333000122220121211012321013130021211312330030320003221223023312313101333101232113130312301022211333211211213111223130133123132

A receiver gives them back as 51.21944 N 2.89721 E, 33.92490 S 18.42409 E and
40.71280 N 74.00601 W. They were made by the same encoder in Python as the frames
above, after it had given all eight of those again.

## What the radio has to do

Everything a transmitter of SUBAUDIO.md has to do, and it is the same two things:

1. **Keep its own voice out of 260 to 300 Hz.** A high-pass on the microphone audio,
   40 dB down at 300 Hz and below, before the limiter. Without it a voice puts as much into
   the band as the data has. Measured with recorded speech at a normal level and the
   data at -30 dBFS: with that high-pass no frame was lost (and none down to -40 dBFS);
   with a gentle 300 Hz high-pass of the 2nd or 4th order, as radio chips have, one in
   seven to two in five (one in twenty or fewer with the data at -25 dBFS); with none,
   half or more. A radio with a gentle high-pass only keeps it on for the voice; it must
   not switch it off. The numbers are in SUBAUDIO-INPUT-IMPLEMENTATION.md, "A recorded
   voice".
2. **Add the data after the limiter**, and after the pre-emphasis, where a CTCSS tone is
   added. The limiter must leave room for its peak, 8 dB over its RMS.

A radio that sends a CTCSS tone adds both. They do not touch: see below.

A radio module that takes only microphone audio puts its own 300 Hz high-pass and
pre-emphasis in the way. The data then goes out much weaker or not at all. It needs the
module's flat input, or its filters off. For the SA818 that is `AT+SETFILTER=1,1,1`:
pre-emphasis, high-pass and low-pass all bypassed (see the field result below).

### The level

**80 Hz RMS deviation**: 30 dB under the 2500 Hz that a full voice peak makes. Its own
peak is 8 dB over that, 200 Hz. It is the level a node sends its own frame at, for the
same reasons: a radio with no decoder hears a low murmur at most, and it costs the voice
1 dB of its peak.

It is enough. After an FM demodulator the noise rises with the frequency, so it is low at
280 Hz. Worked out for a carrier at the edge of what an FM receiver still demodulates
(some 50 dBHz, about 12 dB SINAD on a narrow channel): 80 Hz RMS is then 23 dB over the
noise in its own 39 Hz. The receiver needs 9 dB (measured, below). So the frame is there
for as long as the voice is, with room for a receiver that turns it down on the way.

Not below 40 Hz RMS and not above 250 Hz RMS. On a wide channel (5 kHz) the numbers are
the same in hertz.

### When

- **Only under an over.** The frame goes out while the operator holds the PTT, under the
  voice. The radio never keys up to send one, and never stays keyed to finish one.
- **The first frame begins 300 ms after the carrier is up.** Not earlier: the node's
  receiver, its squelch and its tone decoder need that long.
- **The next one begins a second after a frame has ended**, for as long as the over
  lasts. With the frame of 8 words that is one every 5.5 s.
- **A frame that the end of the over cuts off is lost.** So an over shorter than 4.8 s
  carries no frame of 8 words, and one shorter than 4.0 s no short frame either. That is
  accepted: a kerchunk needs no name.
- **Each frame says what is true when it begins.** The power may change between two
  frames of one over.
- **A radio with a position, and leave to send it, takes turns.** The first frame of an
  over is kind 0 (who and what), the next kind 1 (where), then kind 0, kind 1, and so
  on. A radio with no position (no GPS fix, no phone, no fixed position set), or whose
  operator did not switch it on, sends kind 0 only, as before.
- **So the position is there only in a long over.** The frame of 8 words ends 4.75 s
  after the carrier is up, the position begins a second later and has ended at 11.0 s.
  An over shorter than 11 s carries no position (10.2 s after the short frame). An over
  of 23 s carries it twice. That is accepted: who is talking comes first, and a station
  that says more than a few words is placed.

These times are a habit, as in SUBAUDIO.md. A node takes a frame whenever one comes
while its squelch is open.

## What a node does with it

- **It reads it on its own receiver**, on the audio as the sound card gives it, before
  the tone squelch and the gate. It takes a frame when its squelch is open at the moment
  the frame ends.
- **It drops a node's frame.** A frame of version 0 on the input comes from another
  node: a repeater, a hotspot, a SmartSPOT on the same frequency. It is not a station
  about itself. The node reads it, sees the version and does nothing with it: no log
  line above debug level, nothing in the status.
- **It makes it known.** TailChaser writes one line in its log per over, and puts the
  station in its status (`/status.json`, `/api/v1/status`): while it talks, and in the
  list of the last overs. A dashboard shows `ON4XXX — PortaRF, firmware 1.2.3, 5 W`.
- **It shows a position where it shows the station, and nowhere else.** TailChaser
  writes one more line in its log, puts the position in its status with the time it was
  heard, and its own status page shows it next to the station as a link to a map. It
  does not send it to APRS, to the reflector or to anybody else. It is kept as degrees
  with the callsign and the time, which is what an APRS report would need, should a
  node ever make one; that would be a new setting of the node, off as it comes.
- **It does not send it on.** The repeater's transmitter, the talkgroup and the link to
  another site get the over without the frame. Everything below 300 Hz is taken off
  with the high-pass every transmitter of this format has. A frame that went out again
  would be a station's frame on the repeater's output, under the repeater's own.
- **A repeater may name the station in its own frame.** TailChaser does: from the moment
  it knows the callsign, its frames carry it as the station that is heard (`C`), in the
  tail too. A listener's radio with a decoder then shows who is talking on the repeater.
- **A receiver at another site tells its repeater.** In TailChaser the receive site reads
  the frame and passes what it said over its link, as text; the transmit site shows it
  and names the station as if it had heard it itself. The frame's audio does not travel.
- **Nothing of it goes to the reflector.**
- **It trusts it as much as a callsign said by voice.** Nothing in the frame proves who
  sent it. No access and no setting may depend on it.

A node that does not read it repeats it as part of the audio, unless it sends a frame of
its own: then its own high-pass takes it out.

## What the input does to it

A node hears the frame through a radio, and that is less kind than a node's own
transmitter to a monitor receiver.

- **A CTCSS tone on the input.** The highest tone is 254.1 Hz; the data begins at
  260.5 Hz. The receiver's filter is the transmitter's pulse, 12 symbols long, and it
  has the tone some 50 dB down. Measured: no frame was lost next to any of 67.0, 88.5,
  131.8, 250.3 and 254.1 Hz, with the tone 12 dB and 24 dB over the data. The same for
  mains hum at 250 and 300 Hz, 20 dB over the data.
- **The discriminator output** ("9600", "flat", "data") of the node's radio gives the
  frame as it was sent. That is the output to use.
- **The speaker or line output** has passed the radio's own high-pass and de-emphasis.
  Both tilt 39 Hz a little, and a receiver that compares each symbol with the one
  before does not mind. What matters is how much the high-pass takes at 280 Hz. A
  fourth-order one at 300 Hz takes 4.4 dB, and the noise that came in with the signal
  goes down with it: measured, the frame needed about 1 dB more. A radio that is built to keep
  a 250 Hz tone out of its speaker takes much more, and then the noise of the sound
  card decides. That is not known for any radio yet.
- **An SA818 as the node's receiver** has such a high-pass, on as it comes. In
  TailChaser's `[radio]` section 0 is "the filter is on" and 1 is "bypassed", for each of
  `filter_emphasis`, `filter_highpass` and `filter_lowpass`. **A field result, from the
  operator of the test nodes, not measured here:** on the SA818's audio output, with all
  three bypassed in software (`filter_emphasis = 1`, `filter_highpass = 1`,
  `filter_lowpass = 1`), 260 to 300 Hz passes without any trouble; that was watched for
  a whole day. So that is the setting for a node that reads the frame. With the
  emphasis bypassed the node makes the de-emphasis itself (`[audio] deemphasis = true`),
  and with `[subaudio] input = true` it takes everything below 300 Hz off the audio
  that goes on, a CTCSS tone too. What the SA818 leaves at 280 Hz with its high-pass on
  is still not known.
- **Noise.** The input of a repeater hears weak stations. Measured in white noise, of 101
  frames: all with the data 10 dB over the noise in its own band, 93 to 98 with 8 dB, 59
  to 71 with 6 dB, 7 to 9 with 4 dB. A frame that is taken is right: the Golay code and
  the CRC let nothing wrong through in any of these runs.
- **Two stations at once.** The stronger one wins, or neither does.

## Why it is as it is

- **Version 1, and not a flag.** The header of version 0 has no bit left. A receiver of
  SUBAUDIO.md drops what is not version 0, so nothing built so far shows a station as a
  node.
- **A kind and a length in the header.** The next format (a position, a status, a short
  text) is a new kind, not a version 2, and a receiver that does not know it still
  checks its CRC and steps over it.
- **The callsign in every frame.** Each frame stands alone. A node that catches only the
  second one knows as much as one that caught the first.
- **A number for the radio, not its name.** A name of six characters is four bytes, two
  words more, 0.77 s on the air in every frame. A number is one byte and a table.
- **The firmware in two bytes.** Three whole bytes would be the ninth word's worth: 10
  words instead of 8. 31.31.63 holds 1.2.3 as well as 24.11.3.
- **The power as a number of steps, not in dBm.** A radio is set to 0.5, 1, 5, 8, 25 or
  50 W. Each of those is said exactly. 39 dBm would be shown as 7.9 W.
- **4.1 s.** The frame has to end inside an ordinary over. Every Golay word is 0.384 s,
  so nothing is in it that the node does not show.

## What was not chosen

- **A mode number in a frame of version 0.** All eight are taken, and "7, another" would
  make every receiver show the station as a node and read its bytes as a talkgroup.
- **One of the flags `X F W P`.** SmartSPOT's first text says a receiver does not look at
  them. It would take the frame as a node's.
- **Another sync word.** Safe as well, but every receiver would look for two, and the
  version field is there for this.
- **A burst before or after the voice** (MDC-1200, FFSK, DTMF). It is heard, it needs the
  channel for itself, and it is over before a node's squelch has opened, or it makes
  the over longer.
- **The position in every frame.** It was left out at first, because it says more about
  the operator than a callsign does. It is in now, because it was asked for: a node can
  show where its users are, and pass that to APRS one day. It became a frame of its own
  (kind 1) and not six more bytes in kind 0, for two reasons. A radio without GPS, and
  an operator who does not want it, send exactly what they sent before. And the frame
  that says who is talking stays as short as it was, so it is still in 4.75 s after
  the carrier is up.
- **The position first, or in every over.** The position waits for the second frame,
  so a short over has none. Sending it first would name the station 5 s later in every
  over. A node takes the two kinds in any order, so this is the radio's habit and can
  change without a new format.
- **Height, speed, course, an APRS symbol.** Not now: one byte was left, and it says how
  exact the position is. The five `f` bits of kind 1 and the kinds 2 to 7 are where
  more would go.
- **The locator, a status text.** Not now. The kinds 2 to 7 are where they would go.
- **Sending it to the reflector.** The talkgroup learns who talks from the node's login.
  What a station says of itself stays at the node, its position too.

## What is not known

- **A real radio.** None sends it. Whether a PortaRF's or a SmartSPOT's modulator passes
  260 to 300 Hz flat, and at which point of its transmit chain the data can be added,
  is for their makers to say.
- **A real receiver.** What a repeater's radio leaves of 280 Hz at the output the sound
  card is on: see above. The first thing to measure on a node.
- **Fading and FM clicks.** The measurements are in steady white noise. A station that
  flutters loses bits in bursts; the interleaving is for that (24 bits in a row in a
  frame of 8 words), and it was not tried on such a signal.
- **The deviation.** 80 Hz is worked out, as on the node.
- **The numbers of the table.** 1, 2 and 3 are provisional: written down here, without asking.
- **How it sounds** on the repeater's input to a station that listens there.
- **The licence to send it.** Data under voice, and a callsign sent as data, are the
  operator's to check for a given frequency and country.
