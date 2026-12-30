#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""[parrot]: a simplex node that plays every over back on the air.

    python3 tests/parrot.py ./tailchaser-simplex

A station talks for 3 s. The node sends nothing of it to the talkgroup; when
the over has ended it keys up and transmits it, about as long as it was, at
the level talkgroup audio has, through the same transmit path.
[parrot] max_s is checked by the program (-t).

About 20 seconds. Standard library only.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e_simplex import Checks, Node, Recording, Reflector, Sa818, free_port, voice, write_wav  # noqa: E402

T0 = 1773490000 + 300          # not near a quarter: no identification
CALL = "ON0TST-S"


def conf(port, tmp, audio, extra="[parrot]\nenabled = true\n"):
    return f"""[reflector]
host = 127.0.0.1:{port}
callsign = {CALL}
auth_key = e2e-secret
default_tg = 8

[radio]
freq = 145.400

[tx]
delay_ms = 300
hang_ms = 0
timeout_s = 60

[ident]
callsign = {CALL}
interval_min = 0

[advice]
enabled = false

[gate]
mode = on
hold_s = 0

[audio]
alsa_device = file:{audio}
tx_record = {tmp}/tx.wav

[status]
http_port = {free_port()}
bind = 127.0.0.1

{extra}"""


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "./tailchaser-simplex"
    check = Checks("the parrot: every over played back on the air")
    tmp = tempfile.mkdtemp(prefix="tc-parrot-")
    write_wav(f"{tmp}/v.wav", voice(3.0))
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    node = Node(exe, tmp, "parrot", conf(ref.port, tmp, f"{tmp}/v.wav,pause:12000"), T0, Sa818())
    try:
        time.sleep(16)
    finally:
        rc = node.stop()
        ref.close()
    log = node.logtext()
    check("parrot: on — every over is played back after it (15 s at most)" in log, "the node says it is a parrot")
    kept = [l for l in log.splitlines() if "parrot: " in l and " s kept" in l]
    check(len(kept) == 1, f"the over is kept and played back  [{kept[0].split('[INF] ', 1)[-1] if kept else ''}]")
    check(not ref.all("audio"), f"nothing went to the talkgroup  [{len(ref.all('audio'))} audio packets]")
    net = [l for l in log.splitlines() if "net: PARROT on TG" in l and "transmitted" in l]
    check(len(net) == 1, f"...through the transmit path of talkgroup audio  [{net[0].split('[INF] ', 1)[-1] if net else ''}]")
    rec = Recording(f"{tmp}/tx.wav")
    b = rec.bursts
    if b:
        s, e = rec.span(b[0][0], b[0][1])
        long = (e - s) if s is not None else 0
        check(len(b) == 1 and 2.3 <= long <= 3.6,
              f"one transmission with the over in it: {long:.1f} s of audio (it was 3.0 s)")
        check(b[0][0] >= 1.0 + 2.5, f"...after the over, not during it: keyed at {b[0][0]:.1f} s (the over: 1.0-4.0 s)")
    else:
        check(False, "the node transmitted")
    check(rc == 0, "clean exit")

    for v, ok in (("10", True), ("0", False), ("61", False)):
        path = f"{tmp}/m.conf"
        with open(path, "w") as f:
            f.write(conf(5300, tmp, f"{tmp}/v.wav", f"[parrot]\nenabled = true\nmax_s = {v}\n"))
        t = subprocess.run([exe, "-t", "-c", path], capture_output=True, text=True)
        out = t.stdout + t.stderr
        check((t.returncode == 0) == ok and (ok or "[parrot] max_s must be 1..60" in out),
              f"[parrot] max_s = {v}: {'taken' if ok else 'refused'}")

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
