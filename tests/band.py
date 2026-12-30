#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""The voice band in software, for an SA818 whose own filters are off.

    python3 tests/band.py ./tailchaser-duplex

Two duplex repeaters hear the same input: 150, 1000 and 5000 Hz at once.
[audio] line_gain_db (the TLV320 line-out driver) is read and range-checked.
- chip: [radio] filter_highpass / filter_lowpass = 0, the module's own
  filters do the work: the program passes all three tones on as they came.
- soft: both = 1, the module passes the audio flat: the program makes the
  300-3000 Hz band itself, on what it receives and on what it transmits.
  150 and 5000 Hz are far down on the transmitter, 1000 Hz is as before, the
  module was told to bypass its filters and the log says what is done instead.

About 15 seconds. Standard library only.
"""
import math
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e_simplex import Checks, FS, Node, Recording, Reflector, Sa818, free_port, write_wav  # noqa: E402

T0 = 1773490000 + 300          # not near a quarter: no identification
CALL = "ON0TST"
TONES = (150.0, 1000.0, 5000.0)


def goertzel_db(x, f):
    w = 2 * math.cos(2 * math.pi * f / FS)
    a = b = 0.0
    for v in x:
        a, b = v + w * a - b, a
    amp = math.sqrt(max(a * a + b * b - w * a * b, 0.0)) * 2 / max(len(x), 1)
    return 20 * math.log10(amp / math.sqrt(2) / 32768 + 1e-9)


def conf(port, tmp, name, audio, filt, extra=""):
    return f"""[reflector]
host = 127.0.0.1:{port}
callsign = {CALL}
auth_key = e2e-secret
default_tg = 8

[radio]
freq_rx = 431.200
freq_tx = 438.800
filter_emphasis = 0
filter_highpass = {filt}
filter_lowpass = {filt}

[tx]
delay_ms = 200
hang_ms = 500
timeout_s = 60

[ident]
callsign = {CALL}
interval_min = 0

[advice]
enabled = false

[gate]
mode = off

[audio]
{extra}alsa_device = file:{audio},pause:3000
tx_record = {tmp}/tx-{name}.wav

[status]
http_port = {free_port()}
bind = 127.0.0.1
"""


def run(exe, tmp, name, audio, filt, out):
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    radio = Sa818()
    node = Node(exe, tmp, name, conf(ref.port, tmp, name, audio, filt), T0, radio)
    try:
        time.sleep(10)
    finally:
        rc = node.stop()
        ref.close()
    out[name] = (rc, node.logtext(), radio.first("AT+SETFILTER"))


def levels(path):
    rec = Recording(path)
    b = rec.bursts
    if not b:
        return None
    s, e = b[0]
    mid = (s + e) / 2
    x = rec.audio[int((mid - 1.0) * FS):int((mid + 1.0) * FS)]
    return {f: goertzel_db(x, f) for f in TONES}


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "./tailchaser-duplex"
    check = Checks("the voice band in software (an SA818 with its filters off)")
    tmp = tempfile.mkdtemp(prefix="tc-band-")
    wav = f"{tmp}/three.wav"
    write_wav(wav, [0.08 * sum(math.sin(2 * math.pi * f * i / FS) for f in TONES) for i in range(int(5 * FS))])
    out = {}
    th = [threading.Thread(target=run, args=(exe, tmp, n, wav, filt, out)) for n, filt in (("chip", 0), ("soft", 1))]
    for t in th:
        t.start()
    for t in th:
        t.join()

    rc, log, at = out["chip"]
    lc = levels(f"{tmp}/tx-chip.wav")
    check(at is not None and at[13:] == "0,0,0", f"chip: the module keeps its own filters  [{at}]")
    check("in software, " not in log, "chip: nothing about a band in software in the log")
    check(lc is not None and abs(lc[5000.0] - lc[1000.0]) < 3 and abs(lc[150.0] - lc[1000.0]) < 3,
          "chip: 150, 1000 and 5000 Hz go out as they came  "
          + (" ".join(f"{f:.0f} Hz {v:.1f}" for f, v in lc.items()) if lc else "[not keyed]"))
    check(rc == 0, "clean exit (chip)")

    rc, log, at = out["soft"]
    ls = levels(f"{tmp}/tx-soft.wav")
    check(at is not None and at[13:] == "0,1,1", f"soft: the module is told to bypass its high-pass and low-pass  [{at}]")
    check("radio: the SA818's own high-pass and low-pass filters are off: 300-3000 Hz in software, received and transmitted" in log,
          "soft: the log says the band is made in software, both ways")
    if ls and lc:
        check(ls[1000.0] - lc[1000.0] > -2.0, f"soft: 1000 Hz as before: {ls[1000.0]:.1f} dBFS, chip {lc[1000.0]:.1f}")
        check(ls[1000.0] - ls[5000.0] >= 30, f"soft: 5000 Hz far under 1000 Hz: {ls[1000.0] - ls[5000.0]:.1f} dB (30 needed)")
        check(ls[1000.0] - ls[150.0] >= 30, f"soft: 150 Hz far under 1000 Hz: {ls[1000.0] - ls[150.0]:.1f} dB (30 needed)")
    else:
        check(False, "soft: the repeater transmitted the input")
    check(rc == 0, "clean exit (soft)")
    # [audio] line_gain_db: the TLV320's line-out driver; read and checked (the
    # mixer itself needs the codec, not here)
    for v, ok in (("2", True), ("-6", True), ("12", True), ("13", False), ("-7", False)):
        path = f"{tmp}/lg.conf"
        with open(path, "w") as f:
            f.write(conf(5300, tmp, "lg", wav, 0, f"line_gain_db = {v}\n"))
        t = subprocess.run([exe, "-t", "-c", path], capture_output=True, text=True)
        said = (t.stdout + t.stderr).strip().splitlines()
        check((t.returncode == 0) == ok and (ok or "line_gain_db must be -6..12" in t.stdout + t.stderr),
              f"[audio] line_gain_db = {v}: {'taken' if ok else 'refused'}  [{said[-1] if said else ''}]")

    print(check.title)
    for l in check.lines:
        print(l)
    if check.failed:
        print(f"{check.failed} check(s) FAILED   (files kept in {tmp})")
        return 1
    print("all checks passed")
    shutil.rmtree(tmp, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
