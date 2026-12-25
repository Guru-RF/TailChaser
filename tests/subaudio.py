#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""Test of the data frame under the voice (docs/SUBAUDIO.md).

    python3 tests/subaudio.py ./subaudiotest ./tailchaser-duplex ./tailchaser-simplex

1. The format and the signal by themselves: subaudiotest selftest (the frames
   of the document, a frame with the flags made by a second encoder, the
   modulator against a receiver written from the document, the high-pass).
2. A real tailchaser-duplex with [subaudio] on. A station on its input that
   clips: the frames say the repeater's callsign, SvxLink, the talkgroup and
   "a repeater", and "clipping" from the moment it is known, in the tail too.
   A station that does not clip: no "clipping". An over from the talkgroup:
   the talker's callsign, and no "clipping". Nothing without PTT.
3. A real tailchaser-simplex: the talkgroup over, with the talker's callsign;
   no flags (it is no repeater).

The recording's frames are read by subaudiotest decode. The two programs run
at the same time; about 45 s in all. Standard library only.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e_simplex import (Checks, Node, Recording, Reflector, Sa818, crypto_selftest,  # noqa: E402
                         free_port, voice, write_wav)
from e2e_repeater import overs_at  # noqa: E402


def decode(tool, path):
    """The frames in a recording: (seconds, {key: value})."""
    out = subprocess.run([tool, "decode", path], capture_output=True, text=True, check=True).stdout
    frames = []
    for line in out.splitlines():
        t, *kv = line.split()
        frames.append((float(t), dict(x.split("=", 1) for x in kv)))
    return frames


def within(frames, burst):
    s, e = burst
    return [f for t, f in frames if s <= t <= e]


def show(fr):
    return ", ".join(f"{f['remote']}/{f['flags']}" for f in fr)


def scenario_duplex(tool, exe, tmp, check):
    base = voice(3.0)
    top = max(abs(x) for x in base)
    write_wav(f"{tmp}/hot.wav", [max(-1.0, min(1.0, x * 2.5 / top)) for x in base])   # clipped
    write_wav(f"{tmp}/clean.wav", [x * 0.4 / top for x in base])
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    radio = Sa818()
    hp = free_port()
    conf = f"""[reflector]
host = 127.0.0.1:{ref.port}
callsign = ON0TST
auth_key = e2e-secret
default_tg = 8

[radio]
freq_rx = 431.200
freq_tx = 438.800
bandwidth = narrow
ctcss_rx = 131.8
ctcss_tx = 131.8

[tx]
delay_ms = 200
hang_ms = 6500
timeout_s = 60

[subaudio]
enabled = true
level_db = -30

[ident]
callsign = ON0TST
interval_min = 0

[gate]
mode = on

[audio]
alsa_device = file:pause:3000,{tmp}/hot.wav,pause:9000,{tmp}/clean.wav,pause:30000
tx_record = {tmp}/tx.wav

[status]
http_port = {hp}
bind = 127.0.0.1
"""
    node = Node(exe, tmp, "duplex", conf, 1773490000, radio)
    try:
        ov = overs_at(ref, 2, 25)
        if not check(len(ov) == 2 and len(ov[1]) > 100, "both stations on the input reach the talkgroup"):
            return
        time.sleep(max(0.0, node.t0 + 29.0 - time.monotonic()))
        ref.talk(8, "ON7BBB-P", ov[1])
        time.sleep(11.0)
    finally:
        rc = node.stop()
        ref.close()
    check(rc == 0, f"clean exit on SIGTERM (exit code {rc})")
    log = open(f"{tmp}/duplex.log").read()
    check("subaudio: a data frame goes out under the audio" in log, "the log says the data frame is on")
    rec = Recording(f"{tmp}/tx.wav")
    b = rec.bursts
    if not check(len(b) == 3, f"three transmissions (got {len(b)}: {b})"):
        return
    frames = decode(tool, f"{tmp}/tx.wav")
    hot, clean, net = (within(frames, x) for x in b)
    check(all(f["call"] == "ON0TST" and f["mode"] == "1" and f["tg"] == "8" for f in hot + clean + net),
          "every frame: ON0TST, SvxLink, talkgroup 8")
    check(len(hot) >= 2 and hot[-1]["flags"] == "X--P" and all(f["flags"] in ("---P", "X--P") and
                                                               f["remote"] == "-" for f in hot),
          f"a station on the input that clips: \"clipping\" and \"a repeater\", in the tail too ({show(hot)})")
    check(len(clean) >= 2 and all(f["flags"] == "---P" and f["remote"] == "-" for f in clean),
          f"one that does not clip: only \"a repeater\" ({show(clean)})")
    check(len(net) >= 1 and all(f["flags"] == "---P" and f["remote"] == "ON7BBB-P" for f in net),
          f"an over from the talkgroup: the talker, no \"clipping\" ({show(net)})")
    # the carrier drops when the tail ends, also in the middle of a frame: the
    # last one of a transmission may lose its end
    check(all(f["mended"] == "0" for fr in (hot, clean, net) for f in fr[:-1]),
          "no bit was wrong, but at the end of a transmission")
    quiet = max(max((abs(v) for v in rec.audio[int(b[i][1] * 16000) + 400:int(b[i + 1][0] * 16000) - 400]),
                    default=0) for i in range(2))
    check(quiet == 0, f"nothing without PTT (largest sample between the transmissions: {quiet})")


def scenario_simplex(tool, exe, tmp, check):
    base = voice(3.0)
    top = max(abs(x) for x in base)
    write_wav(f"{tmp}/voice.wav", [x * 0.5 / top for x in base])
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    radio = Sa818()
    hp = free_port()
    conf = f"""[reflector]
host = 127.0.0.1:{ref.port}
callsign = ON0TST-S
auth_key = e2e-secret
default_tg = 7

[radio]
freq = 145.450
bandwidth = wide

[tx]
delay_ms = 900
hang_ms = 6000
timeout_s = 60

[subaudio]
enabled = true

[ident]
callsign = ON0TST
interval_min = 0

[gate]
mode = off

[audio]
alsa_device = file:pause:1000,{tmp}/voice.wav,pause:40000
tx_record = {tmp}/tx.wav

[status]
http_port = {hp}
bind = 127.0.0.1
"""
    node = Node(exe, tmp, "simplex", conf, 1773490000, radio)
    try:
        a0 = ref.wait("audio", 8)
        fl = ref.wait("flush", 8, start=a0[0]) if a0 else None
        packets = [d for _, d in ref.all("audio", a0[0], fl[0])] if fl else []
        if not check(len(packets) > 100,
                     f"a station on the input reaches the talkgroup ({len(packets) * 0.02:.2f} s)"):
            return
        time.sleep(max(0.0, node.t0 + 9.0 - time.monotonic()))
        ref.talk(7, "ON7AAA-X", packets)
        time.sleep(12.0)
    finally:
        rc = node.stop()
        ref.close()
    check(rc == 0, f"clean exit on SIGTERM (exit code {rc})")
    rec = Recording(f"{tmp}/tx.wav")
    b = rec.bursts
    if not check(len(b) == 1, f"one transmission: the talkgroup over, not the station on the input (got {len(b)})"):
        return
    fr = within(decode(tool, f"{tmp}/tx.wav"), b[0])
    check(len(fr) >= 1 and all(f["call"] == "ON0TST-S" and f["tg"] == "7" and f["flags"] == "----" and
                                f["remote"] == "ON7AAA-X" for f in fr),
          f"ON0TST-S, talkgroup 7, the talker ON7AAA-X, no flags ({show(fr)})")


def main():
    args = sys.argv[1:]
    tool = args[0] if len(args) > 0 else "./subaudiotest"
    duplex = args[1] if len(args) > 1 else "./tailchaser-duplex"
    simplex = args[2] if len(args) > 2 else "./tailchaser-simplex"
    st = subprocess.run([tool, "selftest"], capture_output=True, text=True)
    print(st.stdout, end="")
    failed = 0 if st.returncode == 0 else 1
    crypto_selftest()
    tmp = tempfile.mkdtemp(prefix="tailchaser-subaudio-")
    runs = []
    for title, fn, sub in (("the data frame on tailchaser-duplex",
                            lambda d, c: scenario_duplex(tool, duplex, d, c), "duplex"),
                           ("the data frame on tailchaser-simplex",
                            lambda d, c: scenario_simplex(tool, simplex, d, c), "simplex")):
        os.mkdir(f"{tmp}/{sub}")
        check = Checks(title)

        def run(fn=fn, check=check, d=f"{tmp}/{sub}"):
            try:
                fn(d, check)
            except Exception as e:                  # noqa: BLE001 — report, don't hide
                import traceback
                check(False, f"the test itself failed: {e!r}")
                check.note(traceback.format_exc().replace("\n", "\n       "))
        th = threading.Thread(target=run)
        th.start()
        runs.append((check, th, sub))

    for check, th, sub in runs:
        th.join()
        print(check.title)
        print("\n".join(l for l in check.lines if l.strip() not in ("ok", "FAIL")))
        if check.failed:
            failed += check.failed
            try:
                print(open(f"{tmp}/{sub}/{sub}.log").read()[-3000:])
            except OSError:
                pass
    if failed:
        print(f"subaudio: {failed} failed — files kept in {tmp}")
        return 1
    shutil.rmtree(tmp, ignore_errors=True)
    print("subaudio: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
