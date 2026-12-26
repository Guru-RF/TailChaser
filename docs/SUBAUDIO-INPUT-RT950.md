# Sending the station frame from a Radtel RT-950 Pro on Ferrite

[SUBAUDIO-INPUT.md](SUBAUDIO-INPUT.md) describes the frame a user's radio sends under
its voice. The first radio to try it with is a Radtel RT-950 Pro running the Ferrite
firmware. This page says whether that can work, where in Ferrite it would go, what it
would cost, and what has to be measured on the radio first.

**This is a reading of Ferrite's source, and one model on a desk.** Nothing was built,
flashed, keyed or measured on a radio. Ferrite was read at commit `311d29e2` (version
0.9.18, 24 December 2026). The paths below are in the Ferrite repository; the numbers
after the colon are lines at that commit. Where a fact comes from a comment in
Ferrite's source, it is Ferrite's own bench result, not ours.

## The verdict

| | |
|---|---|
| The exact signal of the format (shaped π/4-DQPSK from a sample stream) | **No, as far as the source shows.** The radio's processor has no way to add samples to the live microphone. |
| A frame the node reads all the same, made by stepping the frequency of a 280 Hz tone inside the radio chip | **Probably yes, in software only.** In a model TailChaser's receiver reads it, about 2 dB worse than the real signal. Three things must be measured on the radio first (below). |
| The fields: callsign, power, type, firmware | **Yes.** Ferrite knows all four at key-up. |
| Processor and memory for the sender | **Yes, easily.** The frame is a table of 104 to 176 numbers made once per key-up. |
| Reading a node's frame on the radio ("you clip", "you are off frequency") | **Yes in software**, with one catch: the chip's 300 Hz receive high-pass must be off, and Ferrite forces it on when the channel has a receive tone. |

So: worth a bench test, not yet worth writing the feature. The bench test is small
and Ferrite already has the pieces for it.

**Keep the chip's transmit high-pass on for the voice.** The BK4829's transmit audio
has five stages, each of which software can switch off: the 300 Hz high-pass (REG_2B
bit 2), the 3 kHz low-pass (bit 1), the pre-emphasis (bit 0), the microphone AGC
(REG_19 bit 15) and the ALC (REG_7D bit 6) (`crates/ferrite-core/src/txfilters.rs`,
`crates/ferrite-app/src/term/debug.rs`,
`crates/ferrite-app/src/settings.rs`, Ferrite's own "voice filters" settings). Switching
the high-pass off opens 260 to 300 Hz to the data, but to the voice too, and a voice
there spoils the frame: with recorded speech at a normal level and no high-pass, only
a quarter to a half of the frames were read at the format's -30 dBFS; with a 300 Hz
high-pass of the 2nd or 4th order, six to nine in ten; with one 40 dB down at 300 Hz,
all of them (SUBAUDIO-INPUT-IMPLEMENTATION.md, "A recorded voice"). So the data must be
added after that high-pass with the high-pass on, or the data goes at -20 dBFS,
10 dB over the format's level. Which side of the high-pass each generator sits on is
point 2 below.

**The first bench test needs no voice at all.** In Ferrite's "data" set-up (high-pass,
microphone AGC and ALC off, pre-emphasis and low-pass on; measured flat within 1 dB
from 250 Hz to 2.5 kHz, `crates/ferrite-core/src/txfilters.rs`) DAC1 can play the
format's exact signal at 48 kHz, as an APRS burst is sent. A key-up with only the frame
on it shows whether a node reads it, at what level and with how many bits put right,
before any of the stepped-tone work.

## How the radio makes its transmit audio

- **The microphone goes straight into the radio chip.** The RT-950 Pro has two Beken
  BK4829 chips. The keyed one digitises the microphone itself and does all the audio
  work: high-pass, pre-emphasis, low-pass, microphone AGC, level control, limiter. Its
  transmit register has two values: "with the microphone ADC (voice)" or "with the AF
  DAC (tones and data, microphone off)" (`drivers/bk4829/src/tx.rs:9-12`).
- **The processor never sees the voice.** It is an Artery AT32F403A, a Cortex-M4 with
  floating point at 120 MHz (`crates/ferrite-core/src/model.rs:21-24`,
  `firmware/src/hal/clock.rs:2-3`). Of the microphone it gets only a slow envelope
  for VOX (`crates/ferrite-core/src/vox.rs:72-75`) and the chip's level meter
  (`firmware/src/tasks/radio/tx.rs:421-430`).
- **The processor has one audio output, and it replaces the microphone.** DAC1 plays
  12-bit samples at 48 kHz. A switch (PC12) "routes DAC1 into the BK4829's microphone
  input while it plays" (`firmware/src/hal/audio.rs:10-13`). APRS and SSTV go out
  this way (`firmware/src/tasks/dsp.rs:775-815`). Everything in the source says the
  voice is gone while it plays: the stage that carries the DAC "silences the radio's
  own mic" (`firmware/src/tasks/radio/sat.rs:132-134`), and a note on M17 says the
  chip "can't take M17's 4FSK from DAC1 at the same time" as the microphone
  (`crates/ferrite-core/src/synthfsk.rs:1-4`). The research these two lines point to
  is not in the public repository.
- **And DAC1 would be on the wrong side of the limiter.** What comes in on the
  microphone line passes the whole chain. The format wants the data added after the
  limiter, so that a loud voice does not squash it.
- There is no second way in: no modulation input, no PWM audio; the other DAC drives
  the power amplifier (`firmware/src/hal/pa.rs:1-4`).

So the frame cannot be made from samples. It has to come from inside the chip.

## What the chip can add to a live voice

Two generators in the BK4829 go out together with the microphone.

**The sub-tone generator** (CTCSS and DCS).

- One register sets its frequency, in steps of 0.048 Hz (20.65 counts per Hz,
  `drivers/bk4829/src/lib.rs:279-282`); 280 Hz is a value the field can hold. Another
  sets its level in 127 steps (`drivers/bk4829/src/tx.rs:123-135`).
- Ferrite already changes the tone during a transmission, for satellites
  (`firmware/src/tasks/radio/sat.rs:174-186`).
- The highest tone Ferrite has ever sent is 250.3 Hz
  (`crates/ferrite-core/src/txsuite.rs:21`). 280 Hz is untried.
- Its only phase control is a jump of 120°, 180° or 240°, made for the squelch tail
  (`drivers/bk4829/src/tx.rs:47-52`). The format needs ±45° and ±135°. Not usable.
- It sits after the microphone's 300 Hz high-pass: Ferrite forces that high-pass on
  whenever a sub-tone is sent (`crates/ferrite-radio/src/chip.rs:577-585`). That is
  what the format wants: the voice is cut below 300 Hz and the data added after.
- **The catch: it is the CTCSS generator.** A radio that sends the frame this way
  cannot send a CTCSS tone or a DCS code at the same time. It is no use on a
  repeater that needs a tone to open.

**The tone generator** (two tones; it makes DTMF, the end tone and the 1750 Hz burst).

- Frequency in steps of 0.097 Hz, level in 127 steps per tone
  (`drivers/bk4829/src/tx.rs:166-190`, `drivers/bk4829/src/lib.rs:273-277`).
- Ferrite only uses it with the microphone off. But it does go out under a live
  voice: that was found as a fault. A decoder left switched on "went out as 1000 and
  3300 Hz tones under every key-up" (`firmware/src/tasks/radio/tx.rs:535-539`,
  `crates/ferrite-radio/src/chip.rs:570-572`).
- It leaves the sub-tone generator free for the repeater's CTCSS tone. That makes it
  the better choice, if it passes the measurements.
- Not known: where in the chain it is added (before or after the high-pass and the
  limiter), and what it does at 280 Hz. A comment says the first tone "swells" over
  about 80 ms (`crates/ferrite-radio/src/chip.rs:708-710`).

**Neither can make the format's signal exactly.** That signal changes its size as well
as its phase, to stay inside 260 to 300 Hz. A tone generator makes a tone of constant
size. What it can do is run a little fast or slow for a moment, so that the tone has
turned by the symbol's 45° or 135° when the symbol ends. A receiver that compares each
symbol with the one before sees the same turns. It is the trick by which a P25 radio
with a frequency modulator (C4FM) is read by a receiver made for phase modulation.

## The model: does the node read a stepped tone?

Tried on a desk, with TailChaser's own receiver (`subaudiotest listen`) and the
receiver from the document (`subaudiotest decode`). A script made a 280 Hz tone at
-30 dBFS whose frequency is written a few times per symbol, in the generator's real
steps, each write up to 1 ms late, with white noise added. 20 frames per line, one
noise run each: small numbers, good for a first look and no more. "SNR" is the data
over the noise in its own 39 Hz, as in SUBAUDIO-INPUT-IMPLEMENTATION.md.

| how the tone is stepped | no noise | 10 dB | 8 dB | 7 dB | 6 dB | spilled into 302-340 Hz |
|---|---|---|---|---|---|---|
| the real signal of the format (101 frames, for comparison) | all | 100 % | 97 % | 87 % | 70 % | nothing |
| one frequency per symbol (31 writes a second) | 20, 11 bits mended in each | 1 | 0 | 0 | 0 | 25 dB under the data |
| 8 writes per symbol, the turn spread over the whole symbol | 20 | 17 | 10 | 7 | 3 | 18 dB under |
| 8 writes per symbol, the turn made in the middle half | 20, no bit mended | 19 | 15 | 12 | 6 | 13 dB under |
| 4 writes per symbol, the turn made in the middle half | 20, no bit mended | 19 | 12 | 8 | 1 | 16 dB under |
| a generator that starts its phase again at every write | 0 | 0 | 0 | 0 | 0 | |

What this says:

- **It works when the turn is made quickly in the middle of the symbol**, with 4 to 8
  writes per symbol. The node then needs about 2 dB more signal than for the real
  thing. At the level the format asks for there is far more than that to spare.
- **One write per symbol is not enough.** It is read only on a channel without noise.
- **A little of it lands above 300 Hz**, 13 to 18 dB under the data, where the real
  signal has nothing. A node with `[subaudio]
  input = true` cuts it off with the rest. On a repeater that does not, listeners get a
  slightly rougher hum than from the real signal.
- **Everything depends on the generator keeping its phase** when its frequency is
  written. If it starts again, nothing is read. That is the first thing to measure.
- No wrong frame was read in any run.

The node needs no change for this. If the bench test holds, SUBAUDIO-INPUT.md should
get a paragraph that allows a sender of constant size and says how it steps.

## Where it would go in Ferrite

- **The frame, once per key-up.** Callsign, power, type and firmware are known when
  PTT is pressed (`firmware/src/tasks/radio/tx.rs:204-380`). The frame with type and
  firmware is 128 symbols; with 8 writes per symbol that is a table of 1024 frequency
  words, or 128 symbols and an 8-entry pulse. A few hundred bytes. Ferrite has 96 KB
  of RAM with about 30 KB free, and about 150 KB of flash free (`firmware/memory/rt950.x:8-9`,
  `tools/release-sizes.tsv`, 0.9.18).
- **The timing.** The radio task's own tick is 10 ms
  (`firmware/src/tasks/radio/mod.rs:123`), three per symbol and not exact: too coarse.
  Ferrite has what is needed in a bench command, `afsk-bk`: a hardware timer (TMR5)
  says when, and the radio task writes the chip's register
  (`firmware/src/tasks/radio/afskbk.rs:1-14`). That one does 300 writes a second for
  "about 8 % of the CPU". The station frame needs 125 to 250 writes a second, and
  none between frames. One write takes about 75 µs on Ferrite's bus
  (`firmware/src/tasks/radio/shadow.rs:11-12`).
- **The parts to reuse.** A root-raised-cosine table made at compile time
  (`crates/ferrite-core/src/txtest.rs:202-240`); a Golay(23,12) encoder for DCS
  (`drivers/bk4829/src/lib.rs:284-302`), one parity bit short of the format's
  Golay(24,12); sine tables and a mixer in `digimodes/udsp`. Its CRC-16 is the X.25
  one, not the format's CCITT-FALSE. A new `digimodes/` crate next to `uafsk` is where
  Ferrite keeps such things; it can be tested on a PC against the four frames written
  out in SUBAUDIO-INPUT.md.
- **While keyed** only `tx_tick` runs (`firmware/src/tasks/radio/tick.rs:174-180`).
  The frames start 300 ms after key-up and stop at PTT release, before Ferrite's end
  tone and tail (`crates/ferrite-core/src/txseq.rs:281-309`).

**What Ferrite knows for the fields**

| field | where | |
|---|---|---|
| callsign | `Settings.callsign`, 10 characters (`crates/ferrite-app/src/settings.rs:171-172`) | the frame holds 9; a longer one is cut |
| power | the level Low/Mid/High and a table in tenths of a watt, made for the APRS beacon: 0.5, 2.5 and 9.0 W on 2 m, 1, 5 and 10 W elsewhere (`crates/ferrite-app/src/aprs_live.rs:193-197`) | all of these fit the power byte exactly |
| firmware | the version from Cargo, `0.9.18` (`crates/ferrite-core/src/lib.rs:107`) | fits: up to 31.31.63. It has to be split into three numbers at build time |
| type | one build is one radio: RT-950 Pro or RM-08 (`crates/ferrite-core/src/model.rs:9-61`) | see below |
| position (kind 1) | the GPS module is an ATGM336H on a UART; `drivers/nmea` reads its sentences into `lat_e7` and `lon_e7`, degrees times 10^7, south and west negative (`drivers/nmea/src/lib.rs:3-6`, `32-33`), with `has_fix()` (`124-127`). The app sees it as `Fix { pos, age_s, … }` (`crates/ferrite-app/src/data.rs:361-380`, made in `crates/ferrite-app/src/gpsdata.rs:402-424`) | `v = lat_e7 × 2^23 / (90 × 10^7)`, in 64-bit integers. `fix()` also gives the phone's position and the fixed position of menu 0 6 9 when there is no fix: both may go out (decided 2026-12-26; the frame does not say where a position came from). Two things to decide there: how old a fix may be (the APRS beacon has such a rule, `crates/ferrite-app/src/aprs_live.rs:1628-1633`); and menu 0 6 8 can switch the GPS off while transmitting (`crates/ferrite-app/src/settings.rs:352-353`), which is fine for a fix taken at key-up |
| how exact (kind 1) | the APRS beacon already has "position ambiguity", 0 (exact) to 4 digits dropped (`crates/ferrite-app/src/aprs.rs:67-68`) | the same five values as the byte of kind 1. Sending a position under the voice needs a setting of its own, off as it comes: it is not the APRS beacon |

## The type byte

The proposal, now in the table of SUBAUDIO-INPUT.md: **a number stands for a radio
together with the firmware that sends the frame.** Number 3 is "Radtel RT-950 Pro
running Ferrite", shown by a node as `RT-950 Pro (Ferrite)`.

- The firmware field is three numbers with no name. "0.9.18" says nothing unless the
  type says whose firmware it is.
- The same radio on its maker's firmware would be another number, if that ever sends
  the frame. Ferrite on the RM-08 would be another too: it is another transmitter,
  and a node operator who sees a fault wants to know which.
- The numbers are provisional, 1 and 2 as well. No radio sends any of them yet.

## Reading a node's frame on the radio

A repeater's own frame says what it hears of you: `X` you clip, `F` you are off
frequency, `W` you are weak, `P` it passed. A radio that reads it can show that.
TailChaser sets `X` and `P` today; `F` and `W` never yet (SUBAUDIO.md).

- **The received audio reaches the processor.** It samples the chip's audio output at
  48 kHz and brings it to 24 kHz (`firmware/src/hal/audio.rs:3-9`,
  `crates/ferrite-core/src/audio.rs:40-113`). The software decoders for APRS, SSTV,
  ACARS and CW run on that (`crates/ferrite-core/src/decoders.rs:20-33`). 24 kHz suits
  the receiver in SUBAUDIO.md: 48 samples make one of its 500 Hz values.
- **Cost.** TailChaser's receiver takes 1.8 µs per 20 ms of audio on a desktop PC.
  On this processor that is a percent or two, not measured. It needs a few kilobytes
  of RAM. It has to be written new for Ferrite: there is no phase demodulator and no
  Golay decoder there, and Ferrite takes no GPL code.
- **The catch is the receive high-pass.** The chip cuts below 300 Hz before the audio
  comes out, and Ferrite forces that filter on when the channel has a receive tone
  (`crates/ferrite-radio/src/chip.rs:31-48`), because it is what keeps the CTCSS tone
  out of the speaker. A repeater with the frame usually sends a tone too. To read the
  frame the filter must be off, and then the tone and the frame's hum are in the
  speaker unless the firmware or the speaker removes them. The speaker of a handheld
  gives little at 280 Hz; how it sounds is to be heard.
- **One decoder at a time.** The software decoders share one slot. A frame reader
  would take it from the APRS decoder while it runs.
- **The chip's own CTCSS detector is no help.** It says "tone there or not". It gives
  no phase, and its frequency read-out does not lock above 233.6 Hz
  (`drivers/bk4829/src/lib.rs:674-684`).
- **Only after your own over.** The radio cannot listen to the repeater while it
  transmits. It sees the flags in the repeater's tail, in a frame that begins after
  it lets go; a frame takes 3 to 5 seconds. TailChaser keeps `X` set in the tail
  after the over (SUBAUDIO.md). Whether a whole frame fits in a tail of 3 s (`[tx]
  hang_ms`, the default) is to be tried.

## What has to be measured on the real radio

In this order; each one can end the idea.

1. **Does the generator keep its phase when its frequency is written?** Key into a
   dummy load, write the frequency back and forth, look at the demodulated tone. For
   both generators. If the phase jumps, this way is closed.
2. **Does the tone generator go out under a live voice at 280 Hz**, with the
   microphone's high-pass on, and at what deviation per level step? Is it added
   before or after the limiter: does a loud voice change the tone's level? Does its
   "swell" pump the level?
3. **The same for the sub-tone generator at 280 Hz**, as the second choice: does it
   make a clean 280 Hz, and at what deviation per step?
4. **How steep is the microphone's high-pass?** What is left of a voice in 260 to
   300 Hz? The format wants the voice out of the way there. With recorded speech, a
   2nd-order 300 Hz high-pass lost one frame in five to two in five at -30 dBFS, a
   4th-order one one in seven to one in four, none at all half or more
   (SUBAUDIO-INPUT-IMPLEMENTATION.md, "A recorded voice"). A recording of the radio's
   own transmit audio with a voice and no data, read with `subaudiotest band FILE 260
   300`, answers it.
5. **The level.** The format asks for 80 Hz RMS deviation. Microphone levels differ
   by about 13 dB from radio to radio (`crates/ferrite-core/src/vox.rs:19-23`); does
   the generator's level differ too, or is it fixed by the chip?
6. **The timing on the air**: how late and how uneven the writes come with the
   display and the keys in use, at 125 and at 250 writes a second.
7. **End to end**: the radio into a TailChaser node with `[subaudio] input = true`,
   through the node's real receiver. An SA818 with its three filters bypassed passes
   260 to 300 Hz, by the field result in SUBAUDIO-INPUT.md.
8. **For the receive side**: the response at 280 Hz from the antenna to the
   processor's samples with the receive high-pass off, and what the speaker does
   with the tone and the hum.

## The work

| step | what | size |
|---|---|---|
| 1 | a bench command that keys and steps a generator through a fixed frame, next to `afsk-bk` | small: the timer and the register write are there |
| 2 | the measurements 1 to 6 with it | a day on the bench |
| 3 | the frame builder as a `digimodes/` crate, with host tests against the four frames in SUBAUDIO-INPUT.md | small |
| 4 | the feature: a setting, the start 300 ms after key-up, the stop at release, off for data modes and when the generator is needed otherwise (DTMF, the end tone) | medium: it touches the transmit sequence |
| 5 | a paragraph in SUBAUDIO-INPUT.md for a sender of constant size | small, here |
| 6 | the receive side: a new decoder, the high-pass question, a place on the screen | the largest part |

## The risks

- **The phase** (measurement 1). No way round it.
- **No CTCSS at the same time**, if only the sub-tone generator turns out usable.
- **A rougher signal than the format's**: 2 dB less margin and some hum above 300 Hz.
- **Transmit time.** The writes come from the task that also watches the time-out,
  the battery and the keys while keyed. `afsk-bk` shows it can be done; it is a bench
  command, not something that ran for hours.
- **Ferrite's own rules.** Its licence is PolyForm Noncommercial and it takes no GPL
  code, so nothing of TailChaser's `subaudio.c` can go in: the sender is written from
  the document and checked against its test frames. A change reaches Ferrite as an
  issue with a proposed fix, not as a fork. The radio's calibration is never written.
- **The licence to send it**: data under a voice, on a repeater's input. The same
  open question as in SUBAUDIO-INPUT.md.
