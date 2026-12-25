# Data under the voice

While a node transmits, it can send a short data frame under the voice, the way
RDS sits under broadcast FM. A frame says who the node is, which talkgroup is on,
who is talking, and whether the station on a repeater's input clips, is off
frequency or deviates too wide. A radio with no decoder hears the voice as before.

The format is SmartSPOT's (Guru-RF), and TailChaser sends it the same way, bit for
bit. TailChaser gives the four bits of the header that SmartSPOT sends as 0 a meaning:
the flags of [Header](#header-12-bits). A receiver that does not know them still takes
the frame. This document is meant to be enough to build a receiver or another
transmitter from. The transmitter is `src/subaudio.c`. The receiver in
`tools/subaudiotest.c` was written from this text.

A user's radio can send a frame of its own under its voice, into the node: its callsign,
its type, its firmware and its power. That is a frame of version 1, and it is in
[SUBAUDIO-INPUT.md](SUBAUDIO-INPUT.md). The program has a receiver for it
(`[subaudio] input`), also in `src/subaudio.c`.

It took the place of the callsign tag (`[tag]`, a noise-like signal at 500 to
2800 Hz), which is gone: an old `[tag]` section in a config is read and nothing is
done with it.

**Status.** Shown in software only (`tests/subaudio.py`). Not yet received from the
air, not listened to. It is off unless `[subaudio] enabled = true`. What that leaves
open is in [What is not known](#what-is-not-known).

## In short

| | |
|---|---|
| Where | 260.5 to 299.5 Hz: above the highest CTCSS tone (254.1 Hz), below the voice (300 Hz) |
| Carrier | 280 Hz, suppressed |
| Modulation | π/4-DQPSK, 31.25 symbols a second, root raised cosine pulse, roll-off 0.25 |
| Bit rate | 62.5 bit/s on the air; 27.7 bit/s of content in the longest frame |
| Level | 30 dB under full transmit level as it comes; the peak 8 dB over that |
| Protection | extended Golay (24,12) on every 12 bits, interleaved; CRC-16 over the frame |
| Frame | 3.3 to 5.6 s of symbols, by what it carries |
| How often | the first 300 ms into a transmission, the next one a second after each ends: one every 4.7 to 7.0 s |

## Where it is, and why there

A voice channel on FM has three users of its audio band:

- CTCSS tones, 67.0 to 254.1 Hz.
- The voice, 300 to 3000 Hz.
- A gap of 46 Hz between the two that nothing uses.

The data goes in the gap. That decides the rest:

- **No CTCSS tone is touched.** No energy of the data is put on any tone frequency. A
  decoder for the highest tone, 254.1 Hz, that takes two percent either side listens up
  to 259.2 Hz. The data begins at 260.5 Hz.
- **It is not a tone.** The carrier is suppressed and every bit is scrambled, so the
  energy is spread evenly over 39 Hz for as long as a frame lasts. Nothing in it stands
  still for the 300 ms a tone detector needs, here or anywhere else in the band.
- **It is at the edge of the voice channel, not far under it.** A receiver that cuts off
  below 300 Hz has let go of very little at 280 Hz: a fourth-order high-pass at 300 Hz
  takes 4.4 dB there, where it takes 24 dB at 150 Hz and 52 dB at 67 Hz. So what is left
  at an ordinary radio's speaker or headphone jack is still data. A radio that has its
  high-pass open, as this one has, gets all of it.
- **The voice can be kept out of it.** The transmitter takes the voice away below 300 Hz
  before it limits it (below). The data is then the only thing in its 39 Hz, whoever is
  talking and however loud. That is what makes it work under a talker; the code is for
  the receiver's noise and fading.
- **Noise is low there.** After an FM demodulator the noise rises with frequency. At
  280 Hz it is 17 dB less in each hertz than at 2 kHz.

Two frequencies are named here only to say they are not used: 180 Hz and 240 Hz are
inside the CTCSS range, a few hertz from 179.9 and 241.8 Hz. A steady tone on either
opens the wrong radio.

## The signal

Sample this at any rate; the numbers below do not depend on it.

    s(t) = A · √2 · Re{ e^(j 2π · 280 · t) · Σ_k e^(j φ_k) · h(t − k·T) }

- `T` = 32 ms: 31.25 symbols a second.
- `h` is the root raised cosine pulse with roll-off 0.25, `h(0) = 1 − 0.25 + 1/π`, of
  unit energy in a symbol. The transmitter makes 12 symbols of it (6 either side of the
  middle); a receiver filters with the same pulse.
- `A` is the RMS of the signal. The peak is at most 8.0 dB above it, whatever the
  symbols are.
- `φ_k` is the phase of symbol `k`. Each symbol carries two bits as the turn from the
  symbol before it:

  | bits (first, second) | turn |
  |---|---|
  | 00 | +45° |
  | 01 | +135° |
  | 11 | −135° |
  | 10 | −45° |

  The phase before the first symbol is 0. The phase of the carrier itself means nothing:
  a receiver compares each symbol with the one before. Every symbol turns the carrier by
  an odd number of 45° steps, so the signal never stands still.

Occupied band: 280 ± 19.53 Hz, 260.5 to 299.5 Hz. With the pulse cut to 12 symbols, what
lies below 257.9 Hz is about 51 dB under the signal and what lies above 300 Hz about
47 dB.

The transmitter needs a whole number of samples in a symbol: 256 at 8 kHz, 512 at 16 kHz,
1536 at 48 kHz. At 44.1 kHz this implementation sends nothing.

## The frame

Everything is sent most significant bit first.

    run-in     4 symbols    bit pairs 00 11 00 11; carries nothing
    sync      16 symbols    0x7C5BC622
    header    12 symbols    one Golay word
    body    12·N symbols    N Golay words, interleaved; N = 6, 8, 10 or 12

The sync word as turns per symbol, in the order sent: `01 11 11 00 01 01 10 11 11 00 01
10 00 10 00 10`. Its own shifted copies never agree with it in more than 2.3 of 16
symbols' worth, so a receiver finds the frame by looking for these 16 turns. The run-in
is there so that the first symbol of the sync word has a symbol before it.

### Header: 12 bits

    v v  m m m  T  R  C  X  F  W  P

| bits | |
|---|---|
| `vv` | version: 0. A receiver drops a frame of a version it does not know. Version 1 is a station's own frame, with another header: [SUBAUDIO-INPUT.md](SUBAUDIO-INPUT.md). |
| `mmm` | mode: 0 idle, 1 SvxLink, 2 D-STAR, 3 DMR, 4 YSF, 5 EchoLink, 6 AllStar, 7 another |
| `T` | a talkgroup follows |
| `R` | a signal report follows |
| `C` | the callsign of the station that is heard follows |
| `X` | the station on the input clipped at this receiver's sound card |
| `F` | the station on the input is off frequency |
| `W` | the station on the input deviates too wide |
| `P` | this transmitter repeats its own input: a repeater, not a hotspot or simplex node |

SmartSPOT sends `XFWP` as `0000`, and its first text of this format said a receiver does
not look at them: a receiver that follows that text drops nothing. `X`, `F` and `W` are
about the station on the input of the sender, the one being repeated, so they are only
ever set with `P`, while the input is on the air and in the tail after it; a frame
about a talker from the talkgroup has them at 0. They are warnings for the station
that is talking, to be shown on its radio or a small device next to it.

What TailChaser sets:

- `X` on a repeater (`tailchaser-duplex`) whose own input clips: at least 8 samples at
  full scale in the over, with its speech at -20 dBFS or more (the same test as
  `[audio] capture_auto`, so clicks and the squelch tail do not count). From the moment
  it is known to the end of the over, and in the tail after it.
- `F` and `W`: never yet. They need a receiver that demodulates FM itself and so
  knows the carrier's offset and the deviation; a sound card on a radio's speaker
  or discriminator output does not tell them.
- `P` on `tailchaser-duplex` and `tailchaser-transmitter`; not on `tailchaser-simplex`.

### Body: whole bytes, in this order

| bytes | | when |
|---|---|---|
| 6 | the sender's own callsign | always |
| 3 | talkgroup, 0 to 16 777 215 | `T` |
| 1 | signal report | `R` |
| 6 | callsign of the station that is heard | `C` |
| 2 | CRC | always |

So the body is 8 to 18 bytes. It is filled with 0 bits to a whole number of 12-bit words:

| carries | bytes | words N | symbols in the frame | seconds |
|---|---|---|---|---|
| callsign | 8 | 6 | 104 | 3.33 |
| callsign, report | 9 | 6 | 104 | 3.33 |
| callsign, talkgroup | 11 | 8 | 128 | 4.10 |
| callsign, talkgroup, report | 12 | 8 | 128 | 4.10 |
| callsign, station | 14 | 10 | 152 | 4.86 |
| callsign, report, station | 15 | 10 | 152 | 4.86 |
| callsign, talkgroup, station | 17 | 12 | 176 | 5.63 |
| all of it | 18 | 12 | 176 | 5.63 |

**A callsign** is up to nine characters as one number to the base of 40, in 48 bits. The
alphabet, by value: 0 is no character (the end of a short callsign), 1 to 26 are `A` to
`Z`, 27 to 36 are `0` to `9`, 37 is `/`, 38 is `-`, 39 is any other character. The first
character counts most: `value = c1·40^8 + c2·40^7 + … + c9`. Small letters are sent as
capitals; a longer callsign is cut after nine. `OR7F` is `0x5C3765A70000`.

**A talkgroup** is whatever the mode numbers its destinations with: a talkgroup, a node
number, a module as a number, a DG-ID. A number that does not fit in 24 bits is not sent.

**A signal report** is one byte. The low four bits are the strength: 0 to 9 for S0 to S9,
10 to 15 for S9+10 dB to S9+60 dB. The high four bits are the readability, 1 to 5, or 0
when the sender says nothing of it. `0x59` is 5 and 9; `0x0D` is S9+40 with no readability.

**The CRC** is CRC-16/CCITT-FALSE: polynomial `0x1021`, begun at `0xFFFF`, nothing
reflected, nothing inverted at the end (`"123456789"` gives `0x29B1`). It is taken over
two bytes that hold the header (`0000vvmm mTRCXFWP`, the flags too) and then the body up to
the CRC.

### Protection

Each 12 bits, the header and every word of the body, become 24 with the extended Golay
code: the 12 bits, then 11 check bits, then one parity bit.

- The check bits are the remainder of `word · x^11` divided by
  `x^11 + x^10 + x^6 + x^5 + x^4 + x^2 + 1` (`0xC75`).
- The parity bit makes the number of ones in the 24 even.

`0x001` becomes `0x0018EB`, `0x800` becomes `0x800C75`, `0xABC` becomes `0xABC23C`. Any
two code words differ in at least 8 bits, so three wrong bits in a word are put right.

The header's 24 bits are sent as they are, first. The body's words are interleaved: the
first bit of every word in turn, then the second bit of every word, and so on. Bit `b`
(0 to 23) of word `w` (0 to N−1) is the body's bit number `b·N + w`. A burst of up to
`3·N` wrong bits in a row is put right.

A receiver decodes the header first. Its `T`, `R` and `C` say how many words follow.

### Scrambling

Every bit after the sync word, the header's and the body's, is added modulo 2 to the next
bit of a fixed sequence. The sequence comes from a nine-bit register that starts as
`0x1FF` at the first bit of the header:

    out = reg & 1
    reg = (reg >> 1) | (((reg ^ (reg >> 5)) & 1) << 8)

It begins `1111 1111 1000 0111 1011 1000 0101 1001`. The receiver does the same.

Then the bits go out in pairs, the first bit of a pair first in the table of turns above.

### Frames to check an implementation against

As turns per symbol: `0` is 00, `1` is 01, `2` is 10, `3` is 11.

`OR7F`, SvxLink, talkgroup 26, report `0x09`, station `ON6URE`. Header `0x0F0`, as Golay
`0x0F0BE9`. Body `5C3765A70000 00001A 09 5B9E39548200 E5D6`. Words `5C3E19 7657CF A70B2E
000000 000000 01A79F 0952C1 B9EA7B 395A1D 482CDF 00EE6F 5D6F02`. 176 symbols:

    0303 1330112330120202
    330020301101132023232210223122201032313121112131123232232103111100322011030112
    132132010122012312000102302202000323210122130203001100023302332311023010232123

`OR7F`, idle, nothing else. Header `0x000`. Body `5C3765A70000 FCE8`. Words `5C3E19 7657CF
A70B2E 000000 FCE2BE 800C75`. 104 symbols:

    0303 1330112330120202
    333320132320131221010103101320021133111312030230222133131302012103201131113122310013

`ON6URE/P`, DMR, talkgroup 2062. Header `0x1C0`, as Golay `0x1C09F7`. Body `5B9E39556BC0
00080E A3E4`. 128 symbols:

    0303 1330112330120202
    320320321033003311123303133023101213213022211122022030330222120210230223331032210010320133223012321200332202

`ON0TST`, SvxLink, talkgroup 8670, `X` and `P`. Header `0x0C9`. 128 symbols:

    0303 1330112330120202
    330301303112022303112203122322000303233022311322002020131022122201330133213333320000303120022331232111103111

The first three were made by a second implementation of this text, in another
language; the last by a third (in Python, from this text alone), which also gives the
first three. `tools/subaudiotest.c` holds the transmitter to all four.

## The bit rate, and why it is enough

62.5 bit/s is what 39 Hz carries at two bits a symbol. Half of it is the code.

The longest frame is 156 bits of content: the header's 12 and 18 bytes. With the code,
the sync word and the run-in that is 176 symbols, 5.63 s. What changes on a node
changes slowly: a talker holds the channel for several seconds, the talkgroup for
minutes, the callsign never. A frame of 3.3 to 5.6 s, repeated a second after it ends,
gives a listener who tunes in everything within 14 s at the worst and usually within 7.

It cannot be much faster where it is. A wider signal would reach a CTCSS tone or the
voice. More bits a symbol would need a cleaner channel than a handheld at the edge of
coverage gives.

## The level, and what the transmitter does around it

The data is added where a CTCSS tone would be: after the transmit level, the
pre-emphasis and the limiter, as the last thing before the sound card (`audio.c`). The
emphasis does not bend it and the limiter does not see it. It is on for as long as the
transmitter is keyed, the tail too.

- **Level.** `[subaudio] level_db`, the RMS of the data in dB under full transmit
  level, -45 to -20, -30 as it comes. `[tx] level_db` is added to it, as to everything
  else that is sent, so it keeps its deviation when the transmit level is changed. On a
  node set to 2500 Hz at full level (README, "2500 Hz, also on a wide node") -30 is
  some 80 Hz RMS.
- **Peak.** At most 8.0 dB over the RMS: 22 dB under full level as it comes. That much
  is taken off the limiter's ceiling (`[tx] limit_db`) for the whole transmission, so
  the sum never goes over it and the voice is as loud between two frames as under one.
  With the ceiling 3 dB under full level, as on the nodes, it costs the voice 1.0 dB of
  its peak.
- **The voice below 300 Hz.** While it is on, everything that is sent passes a
  tenth-order inverse Chebyshev high-pass before the transmit level and the limiter:
  40 dB down at 300 Hz and everywhere below, 3 dB down at 343 Hz. Without it a voice
  would put as much into 260 to 300 Hz as the data has: a woman's pitch is often there.
  The limiter makes a little of it again. (SmartSPOT measured that on four speakers hard
  into its limiter: the worst second left the voice 28 dB under the data in 262 to
  298 Hz.)
- **What the voice loses.** About 10 dB in 300 to 340 Hz. From 400 Hz up it is the same
  within 0.1 dB.

Any transmitter of this format has to do the same two things: keep its own voice out of
260 to 300 Hz, and add the data after its limiter.

A frame begins 300 ms after the key, and not before the TX delay (`[tx] delay_ms`) is
over, so that a receiver's squelch is open and the first frame already names who is
talking. The next one begins one second after a frame's last pulse has ended. Each frame
is made from what is true at the moment it begins. The carrier drops at the end of the
tail also in the middle of a frame, and that frame is lost. These times are this
transmitter's habit and no part of the format: a receiver takes a frame whenever one
comes.

## Why no CTCSS detector confirms a tone

For any decoder:

- There is no energy to speak of on any tone. Below 257.9 Hz the data has about 50 dB
  less than in its own band.
- Where it is, it is flat. A tone decoder asks for one frequency that stands out from
  what is around it. A scrambled, suppressed-carrier signal has no such frequency.
- It is 11 dB under a real tone. A real tone beside it is decoded as before.

SmartSPOT tested the signal against its own software CTCSS detector, looking for all
38 tones at once: no tone was found in the data alone at -30 and at -20 dBFS, under a
loud voice, or after a 300 Hz high-pass and de-emphasis; a real tone of 250.3 Hz or
88.5 Hz next to it, also 20 dB weaker, was found, and no other. TailChaser sends no
CTCSS tone of its own; the radio of a repeater may.

## Receiving it

1. Multiply by `e^(−j 2π · 280 · t)`.
2. Filter with the same root raised cosine pulse. That is also what keeps the voice from
   300 Hz up out: use at least 12 symbols of the pulse.
3. Take one value a symbol and multiply each by the conjugate of the one before. That is
   the turn.
4. Look for the 16 turns of the sync word, at each place in the symbol where the symbols
   may be. Where they fit best is the timing; the angle of what is left over is the
   error of the carrier.
5. Decide each turn for the nearest of ±45° and ±135°. Take the scrambling off. Decode
   the header's Golay word, then as many words as it says, with the interleaving undone.
6. Check the CRC. Drop the frame if it is wrong.

From an ordinary radio's speaker or headphone output the signal has passed the radio's
high-pass and de-emphasis. Both tilt 39 Hz very little and a differential receiver does
not mind. It is weaker there, by how steep that radio's high-pass is at 280 Hz. From a
discriminator or "9600" output it is as it was sent.

Tested with the receiver of `tools/subaudiotest.c` (`make NOGPIO=1 check`):

| what it is given | frames |
|---|---|
| frames alone, of four kinds, every flag, at -45 and -20 dB | all, no bit wrong |
| what `tailchaser-duplex` transmits: a station that clips, one that does not, a talkgroup over | all, with `X` and `P`, `P`, and the talker with `P` |
| what `tailchaser-simplex` transmits: a talkgroup over | the talker, no flags |

SmartSPOT's receiver had every frame also under a voice and a CTCSS tone, after a
300 Hz high-pass, de-emphasis and FM noise, and in white noise 9 dB under the data in
its own band.

## What a radio with no decoder hears

On a radio that cuts off below 300 Hz: the voice, and a low murmur at 280 Hz that its
high-pass has turned down further. Before that high-pass the murmur is 14 dB under a
voice at -16 dBFS and steady; it is the level and the pitch of a high CTCSS tone that
leaks through, which users of 250.3 Hz know. Small speakers give little at 280 Hz.

This was worked out, not listened to. If it is heard too much, `level_db` goes down to
-45; the receiver above still had every frame at that level without noise.

## What was not chosen

- **Below 67 Hz.** Free of tones and of voice, but it relies on a transmitter and a
  receiver passing 40 Hz, next to mains hum, and nothing of it reaches the speaker
  output of an ordinary radio.
- **Across the CTCSS band at a low level.** It would have room for a faster signal. It
  touches every tone, and coexists with them only by being weak.
- **Spread thinly over the voice band.** It survives every receiver. Under a talker it
  gets a bit or two a second through, or it is heard as hiss.
- **Two tones, as FSK.** Each tone stands for as long as the bits repeat.

## Configuration

    [subaudio]
    enabled  = true     # off as it comes
    level_db = -30      # RMS of the data, dB under full transmit level: -45 .. -20
    input    = false    # read a station's own frame on the receiver: SUBAUDIO-INPUT.md

The callsign is `[reflector] callsign` (ON0ABC-S on a simplex node), or `[ident]
callsign` without one. The mode is 1, SvxLink. The test transmission (USR1, `[tx]
test_s`) goes out without it: its tones alone, for `tools/devcal.py`.

What a frame says, by what is on the air:

| | talkgroup | station | flags |
|---|---|---|---|
| a station on a repeater's input, and the tail after it | the selected one | its callsign, from the moment it said it in a frame of its own (`[subaudio] input`); else none | `P`, and `X` when it clipped |
| an over from the talkgroup | the one it is on | its callsign; a longer one than nine characters without what follows the dash | `P` on a repeater |
| the identification or an announcement, nobody talking | the selected one | | `P` on a repeater |

No signal report is sent.

## What is not known

- **The radio.** Whether the transmitter passes 260 to 300 Hz was not measured. Fed at
  a microphone input, a radio's own 300 Hz high-pass and pre-emphasis are in the way
  and the data goes out weaker by what they take at 280 Hz, or not at all. Fed at a
  flat (data, "9600") input it should pass as it is.
- **Deviation.** 80 Hz RMS is worked out from the 2500 Hz of full level, not measured.
- **`F` and `W`.** Defined, not sent: see [Header](#header-12-bits).
- **Other radios' decoders.** The reasoning above holds for a decoder that listens within
  two percent of its tone. A decoder for 254.1 Hz that is much wider than that was not
  tried, and no radio was.
- **DCS.** Not looked at. TailChaser sends none.
- **How it sounds.** See above.
- **The licence to send it.** Whether data under voice is allowed on a given frequency is
  the operator's to check.
