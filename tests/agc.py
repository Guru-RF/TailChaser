#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""The receive normaliser on generated overs.

    python3 tests/agc.py ./agctest

The same talker at five very different levels — a station with hardly any
deviation up to one that overdrives the receiver — must come out of the
normaliser equally loud, without clipping, and noise alone must not be blown
up to speech level in an instant. No peak comes above the ceiling
([audio] normalize_peak_db, -1 dBFS). A noisy station that pauses between its
words: the noise in the pauses is not pulled up ("breathing").

What the transmitter does after it ([tx] compress, the look-ahead limiter):
compressed speech is louder at the same peaks, and with [tx] limit_emphasis
its peaks stay under the ceiling also as the radio's pre-emphasis makes them.
"""
import math
import wave
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e_receiver import noise, voice, write_wav   # noqa: E402


def dbfs(peak):
    return 20 * math.log10(max(peak, 1) / 32768.0)


CEIL = 32767 * 10 ** (-1 / 20)       # the default ceiling, -1 dBFS

LINE = re.compile(r"in\s+(-?[\d.]+)\s+out\s+(-?[\d.]+)\s+settled\s+(-?[\d.]+) dBFS\s+gain\s+([+-]?[\d.]+) dB\s+peak\s+(\d+)")


def run(exe, *args):
    out = subprocess.run([exe, *args], capture_output=True, text=True, check=True).stdout
    rows = [LINE.search(l) for l in out.splitlines()]
    return [tuple(float(x) for x in m.groups()) for m in rows if m]


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "./agctest"
    tmp = tempfile.mkdtemp(prefix="tailchaser-agc-")
    failed = 0

    def check(ok, what):
        nonlocal failed
        print(("  ok   " if ok else "  FAIL ") + what)
        failed += 0 if ok else 1

    base = voice(5.0)
    top = max(abs(x) for x in base)
    scales = {"whisper": 0.02, "quiet": 0.04, "normal": 0.15, "loud": 0.5, "overdriven": 0.98}
    results = {}
    for name, peak in scales.items():
        path = f"{tmp}/{name}.wav"
        write_wav(path, [x * peak / top for x in base])
        # each level on a fresh normaliser: nothing carried over from the one before
        results[name] = run(exe, path)[0]
    ins = [r[0] for r in results.values()]
    settled = [r[2] for r in results.values()]
    for name, r in results.items():
        print(f"       {name:<11} in {r[0]:6.1f} dBFS -> {r[2]:6.1f} dBFS (gain {r[3]:+.1f} dB, peak {int(r[4])})")
    check(max(ins) - min(ins) > 30, f"the test overs are {max(ins) - min(ins):.0f} dB apart going in")
    check(max(settled) - min(settled) <= 3.0,
          f"...and within {max(settled) - min(settled):.1f} dB of each other coming out (3 dB allowed)")
    check(all(abs(s + 20.0) <= 3.0 for s in settled), "every one of them ends up at the -20 dBFS target (±3 dB)")
    hi = max(r[4] for r in results.values())
    check(hi <= CEIL + 1, f"no peak above -1 dBFS: no clipping, here or after the voice codec ({dbfs(hi):.2f} dBFS)")

    # the first second of an over: the gain of the over before it is the starting point
    two = run(exe, f"{tmp}/loud.wav", f"{tmp}/quiet.wav")
    check(abs(two[1][2] + 20.0) <= 3.0, f"a quiet station right after a loud one is brought up as well ({two[1][2]:.1f} dBFS)")
    two = run(exe, f"{tmp}/quiet.wav", f"{tmp}/loud.wav")
    # (the gain of the quiet one, about +25 dB, meets an overdriven station: the soft clip catches it)
    two = run(exe, f"{tmp}/quiet.wav", f"{tmp}/overdriven.wav")
    check(dbfs(two[1][4]) > -3.0 and two[1][4] <= CEIL + 1 and abs(two[1][2] + 20.0) <= 3.0,
          f"an overdriven station right after a quiet one is taken down at once, its first peaks "
          f"rounded off under the ceiling ({dbfs(two[1][4]):.2f} dBFS, -1 allowed)")
    r = run(exe, "-p", "-3", f"{tmp}/quiet.wav", f"{tmp}/overdriven.wav")[1]
    check(-4.0 < dbfs(r[4]) <= -3.0 + 0.01, f"another ceiling is honoured: peaks at {dbfs(r[4]):.2f} dBFS for -3")

    # limits
    r = run(exe, "-g", "6", f"{tmp}/whisper.wav")[0]
    check(r[3] <= 6.2, f"max gain is respected: +{r[3]:.1f} dB with a 6 dB limit")
    r = run(exe, "-t", "-26", f"{tmp}/normal.wav")[0]
    check(abs(r[2] + 26.0) <= 3.0, f"another target is honoured: {r[2]:.1f} dBFS for -26")

    # a noisy station, with pauses between its words: the gain holds through a pause
    fs, word, gap = 16000, 0.7, 0.5
    talk = voice(word)
    tt = max(abs(x) for x in talk)
    sig = []
    for i in range(7):
        sig += [x * 0.3 / tt for x in talk] + [0.0] * int(gap * fs)
    hiss = noise(len(sig) / fs, 0.012)
    sig = [a + b for a, b in zip(sig, hiss)]
    write_wav(f"{tmp}/pauses.wav", sig)
    run(exe, "-o", f"{tmp}/pauses-out.wav", f"{tmp}/pauses.wav")
    with wave.open(f"{tmp}/pauses-out.wav") as w:
        raw = w.readframes(w.getnframes())
    out = [int.from_bytes(raw[i:i + 2], "little", signed=True) / 32768 for i in range(0, len(raw), 2)]

    def rms_db(x, a, b):
        seg = x[int(a * fs):int(b * fs)]
        return 10 * math.log10(sum(v * v for v in seg) / len(seg) + 1e-12)

    swing = []
    for i in range(2, 7):                       # after the first two words: settled
        t0 = i * (word + gap)
        w_in, w_out = rms_db(sig, t0, t0 + word), rms_db(out, t0, t0 + word)
        p_in, p_out = rms_db(sig, t0 + word + 0.3, t0 + word + 0.45), rms_db(out, t0 + word + 0.3, t0 + word + 0.45)
        swing.append((p_out - w_out) - (p_in - w_in))
    check(max(swing) <= 1.0,
          f"a noisy station's pauses: the noise is not pulled up between the words "
          f"({max(swing):+.1f} dB at most against the speech, 1 dB allowed)")

    # ---- the transmitter: the compressor and the look-ahead limiter ----
    def load(path):
        with wave.open(path) as w:
            raw = w.readframes(w.getnframes())
        return [int.from_bytes(raw[i:i + 2], "little", signed=True) / 32768 for i in range(0, len(raw), 2)]

    a = math.exp(-2 * math.pi * 300 / 16000)
    norm = 1 / math.sqrt(1 + a * a - 2 * a * math.cos(2 * math.pi * 1000 / 16000))

    def measure(args):
        run(exe, "-t", "-20", *args, "-o", f"{tmp}/tx-out.wav", f"{tmp}/tx.wav")
        x = load(f"{tmp}/tx-out.wav")
        fr = 320
        e = [sum(v * v for v in x[o:o + fr]) / fr for o in range(0, len(x) - fr, fr)]
        loud = [v for v in e if v >= max(e) / 63]
        speech = 10 * math.log10(sum(loud) / len(loud))
        peak = 20 * math.log10(max(abs(v) for v in x))
        emph = 20 * math.log10(max(abs((x[i] - a * x[i - 1]) * norm) for i in range(1, len(x))))
        return speech, peak, emph

    talk = voice(8.0)
    tt = max(abs(x) for x in talk)
    write_wav(f"{tmp}/tx.wav", [x * 0.5 / tt + n for x, n in zip(talk, noise(8.0, 0.002))])
    plain = measure(["-l", "-3"])
    comp = measure(["-c", "2,-10,3", "-l", "-3"])
    emph = measure(["-c", "2,-10,3", "-l", "-3,e"])
    check(comp[0] - plain[0] >= 2.0 and comp[1] <= -3.0 + 0.05,
          f"[tx] compress 2:1 above -10 dBFS, +3 dB: speech {comp[0] - plain[0]:+.1f} dB louder "
          f"({plain[0]:.1f} -> {comp[0]:.1f} dBFS), its peaks still under the -3 dBFS ceiling ({comp[1]:.1f})")
    check(comp[2] > -3.0 and emph[2] <= -3.0 + 0.15 and emph[0] - comp[0] > -0.5,
          f"[tx] limit_emphasis: as the radio's pre-emphasis makes it the peaks went {comp[2]:.1f} dBFS, "
          f"now {emph[2]:.1f} (ceiling -3), the speech as loud ({emph[0]:.1f} dBFS)")

    # noise below the floor is left alone
    write_wav(f"{tmp}/hiss.wav", noise(3.0, 0.0002))
    r = run(exe, f"{tmp}/hiss.wav")[0]
    check(r[1] < -50.0, f"the hiss of an empty channel is not amplified to speech level ({r[1]:.1f} dBFS)")

    print("\nall checks passed" if not failed else f"\n{failed} check(s) FAILED   (files kept in {tmp})")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
