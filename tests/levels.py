#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""The levels in the admin portal, against a running tailchaser-duplex.

    python3 tests/levels.py ./tailchaser-duplex

The input level is measured on recordings that stand in for a station on the
input: a voice at the right level, a weak one, one that clips, noise without
a voice, and nothing at all. The node runs on a file, so there is no sound
card to set: the gain it works out is on the scale of a WM8960, and it is
looked for in the answer and in the configuration file. The output level and
the test transmission are looked for in the recording of what would be sent.

[audio] capture_auto: overs that clip at the sound card, one after the other;
and quiet overs with only a burst at full scale (a squelch tail), which do not count.
On the third the input gain goes 2 dB down by itself, and the levels in dBFS
the receiver is judged by move with it, in the configuration too.
"""
import math
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from admin import Client, wait_up                                   # noqa: E402
from e2e_simplex import Recording, free_port, noise, voice, write_wav   # noqa: E402

failed = 0
NODES = []
PASSWORD = "a-better-password"
TARGET, PEAK = -24.0, -9.0


def check(ok, what):
    global failed
    print(f"  {'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        failed += 1


def wm8960_db(pct):
    """[audio] capture_pct on a WM8960, in dB: as `amixer set Capture N%`."""
    return -17.25 + 0.75 * math.ceil(pct * 63 / 100)


class Node:
    """tailchaser-duplex on one recording. The admin's state file is kept
    from run to run, so the password is set once."""

    def __init__(self, exe, tmp, name, audio, extra=""):
        self.conf, self.rec = f"{tmp}/{name}.conf", f"{tmp}/{name}-tx.wav"
        port = free_port()
        with open(self.conf, "w") as f:
            f.write(f"""[reflector]
host = 127.0.0.1:1
callsign = ON0TST
auth_key = secret-link-key
default_tg = 8
[radio]
type = none
cos_line = 12
ptt_line = 16
[ident]
callsign = ON0TST
interval_min = 0
[tx]
delay_ms = 100
hang_ms = 300
test_s = 2
[gate]
mode = off
[audio]
alsa_device = file:{audio}
tx_record = {self.rec}
capture_pct   = 50         # as it was set by hand
{extra}
[status]
http_port = {port}
bind = 127.0.0.1
admin_file = {tmp}/admin.conf
""")
        self.base = f"http://127.0.0.1:{port}"
        self.log = f"{tmp}/{name}.log"
        self.proc = subprocess.Popen([exe, "-c", self.conf], stderr=open(self.log, "w"))
        NODES.append(self)
        self.t0 = time.time()
        assert wait_up(self.base), "the node did not come up"
        self.c = Client(self.base)
        if os.path.exists(f"{tmp}/admin.conf"):
            code, r = self.c.call("/admin/api/login", {"user": "admin", "pass": PASSWORD})
        else:                                   # a new node: admin / admin, which has to be changed
            code, r = self.c.call("/admin/api/login", {"user": "admin", "pass": "admin"})
            code, r = self.c.call("/admin/api/password", {"old": "admin", "new": PASSWORD})
        assert r.get("ok"), r

    def at(self, t):
        """Wait until t seconds after the start (the file begins after 1 s)."""
        time.sleep(max(0.0, self.t0 + t - time.time()))

    def measure(self, seconds=5):
        code, r = self.c.call("/admin/api/levels/measure", {"seconds": seconds})
        assert r.get("ok"), r
        seen_running = False
        end = time.time() + seconds + 6
        while time.time() < end:
            time.sleep(0.25)
            code, r = self.c.call("/admin/api/levels")
            if r["m"]["state"] == "measuring":
                seen_running = True
                self.progress = r["m"]
            elif seen_running or r["m"]["note"]:
                return r
        return r

    def conf_text(self):
        return open(self.conf).read()

    def stop(self):
        self.proc.terminate()
        self.proc.wait(timeout=10)
        return Recording(self.rec)


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "./tailchaser-duplex"
    tmp = tempfile.mkdtemp(prefix="tailchaser-levels-")
    print("the levels in the admin portal")
    talk = voice(9.0)

    def wav(name, gain, samples=None):
        write_wav(f"{tmp}/{name}.wav", [max(-1.0, min(1.0, s * gain)) for s in (samples or talk)])
        return f"pause:1500,{tmp}/{name}.wav"

    try:
        # ---- a voice, as it happens to come in ----
        n = Node(exe, tmp, "first", wav("first", 0.25))
        code, r = n.c.call("/admin/api/session")
        check(r["levels"] is True, "the session says there are levels on this program")
        code, r = n.c.call("/admin/api/levels")
        check(r["ok"] and r["measure"] and r["tx"] and r["capture_pct"] == 50 and abs(r["capture_db"] - wm8960_db(50)) < 0.01
              and r["m"]["state"] == "none" and r["tx_level_db"] == 0.0 and r["target_db"] == TARGET and r["peak_max_db"] == PEAK,
              "the levels as they are: input gain 50 (6.75 dB on a WM8960), nothing measured yet")
        code, r = Client(n.base).call("/admin/api/levels")
        check(code == 401, "not without a login")
        code, r = n.c.call("/admin/api/levels/measure", {"seconds": 2})
        check(r["ok"] is False, "a measurement of 2 seconds is refused (5 to 120)")
        n.at(1.2)
        r = n.measure()
        m = r["m"]
        want = min(TARGET - m["speech_db"], PEAK - m["peak_db"])
        check(m["state"] in ("too weak", "too loud") and m["voiced_ms"] >= m["need_ms"] and m["clipped"] == 0
              and abs(m["change_db"] - want) < 0.15 and -45 < m["speech_db"] < -10 and m["peak_db"] > m["speech_db"] + 6,
              f"a voice is measured: speech {m['speech_db']:.1f} dBFS, peaks {m['peak_db']:.1f}, "
              f"{m['voiced_ms'] / 1000:.1f} s of voice; the gain is to change by {m['change_db']:+.1f} dB")
        check(n.progress["elapsed_ms"] > 0 and n.progress["seconds"] == 5 and n.progress["now_db"] > -80,
              "while it runs the page is told how far it is, and how loud it is now")
        got = wm8960_db(m["to_pct"]) - wm8960_db(50)
        check(m["to_pct"] not in (-1, 50) and abs(got - want) < 0.5 and abs(m["applied_db"] - got) < 0.06 and m["saved"] is True
              and r["capture_pct"] == m["to_pct"],
              f"the input gain goes from 50 to {m['to_pct']} ({got:+.2f} dB: the nearest step of the sound card)")
        text = n.conf_text()
        check(f"\ncapture_pct   = {m['to_pct']}\n" in text and text.count("capture_pct") == 1 and "tx_record" in text
              and "host = 127.0.0.1:1" in text,
              "...and is saved in the configuration as [audio] capture_pct, the rest of the file as it was")
        log = open(n.log).read()
        check("level: measuring the input level for 5 s" in log and "BLOCKED" in log and "released" in log,
              "receiver and transmitter were held for the measurement, and released after it")
        first, first_gain = m, 0.25
        rec = n.stop()
        check(not any(rec.keyed[:int(6.0 / 0.02)]) and rec.audio_while_unkeyed() == 0,
              "nothing was transmitted while it measured, though there was a station on the input of a repeater")

        # ---- the same voice at the level the gain is set for ----
        right = first_gain * 10 ** (want / 20)
        n = Node(exe, tmp, "good", wav("good", right))
        n.at(1.2)
        r = n.measure()
        m = r["m"]
        check(m["state"] == "good" and m["to_pct"] == -1 and r["capture_pct"] == 50 and "capture_pct   = 50 " in n.conf_text()
              and abs(m["speech_db"] - (first["speech_db"] + want)) < 0.7 and "nothing to change" in m["note"],
              f"at the right level (speech {m['speech_db']:.1f} dBFS, peaks {m['peak_db']:.1f}): good, nothing is changed")

        # the station talks on: the repeater has it now, and is busy
        time.sleep(1.0)
        r = n.measure()
        check(r["m"]["state"] == "none" and "busy" in r["m"]["note"] and r["capture_pct"] == 50,
              "with a station on the air the measurement does not start: the node is busy")
        rec = n.stop()
        check(len(rec.bursts) == 1 and rec.bursts[0][0] > 6.0,
              "...and after the measurement the repeater works as before: it repeats the station")

        # ---- a weak one ----
        n = Node(exe, tmp, "weak", wav("weak", right / 8))
        n.at(1.2)
        r = n.measure()
        m = r["m"]
        check(m["state"] == "too weak" and abs(m["change_db"] - 18.06) < 0.8 and m["to_pct"] > 50
              and abs(wm8960_db(m["to_pct"]) - wm8960_db(50) - m["change_db"]) < 0.5,
              f"18 dB weaker (speech {m['speech_db']:.1f} dBFS): too weak, the gain goes up by {m['applied_db']:+.1f} dB "
              f"(50 to {m['to_pct']})")
        n.stop()

        # ---- too weak for the sound card to make up ----
        n = Node(exe, tmp, "faint", wav("faint", right / 60))
        n.at(1.2)
        r = n.measure()
        m = r["m"]
        check(m["state"] == "too weak" and m["to_pct"] >= 99 and m["applied_db"] < m["change_db"] - 3
              and "turn the receiver's audio up" in m["note"],
              f"35 dB weaker: the gain goes as far as it can ({m['to_pct']}, {m['applied_db']:+.1f} of {m['change_db']:+.1f} dB) "
              "and the page says to turn the receiver up")
        n.stop()

        # ---- one that clips ----
        n = Node(exe, tmp, "clip", wav("clip", right * 40))
        n.at(1.2)
        r = n.measure()
        m = r["m"]
        check(m["state"] == "clipped" and m["clipped"] > 100 and m["change_db"] <= -10.0 and m["to_pct"] < 50
              and m["peak_db"] > -0.1 and "Measure again" in m["note"],
              f"a clipping input ({m['clipped']} samples at full scale): the gain goes down by {-m['applied_db']:.1f} dB, "
              "and the page asks to measure again")
        n.stop()

        # ---- noise without a voice: an open squelch, a carrier ----
        n = Node(exe, tmp, "noise", wav("noise", 1.0, noise(9.0, 0.08)))
        n.at(1.2)
        r = n.measure()
        m = r["m"]
        check(m["state"] == "no voice" and m["to_pct"] == -1 and r["capture_pct"] == 50 and "capture_pct   = 50 " in n.conf_text()
              and m["all_db"] > -30 and "Nothing was changed" in m["note"],
              f"noise without a voice ({m['all_db']:.0f} dBFS, {m['voiced_ms']} ms taken for a voice): refused, nothing is changed")
        n.stop()

        # ---- nothing at all ----
        n = Node(exe, tmp, "silence", "pause:60000")
        n.at(1.2)
        code, r = n.c.call("/admin/api/levels/measure", {"seconds": 30})
        time.sleep(1.0)
        code, r = n.c.call("/admin/api/levels")
        check(r["m"]["state"] == "measuring" and r["m"]["seconds"] == 30, "a measurement of half a minute is running")
        code, r = n.c.call("/admin/api/levels/test", {})
        check(r["ok"] is False and "measured" in r["error"], "no test transmission while it measures")
        code, r = n.c.call("/admin/api/levels/cancel", {})
        time.sleep(0.5)
        code, r = n.c.call("/admin/api/levels")
        check(r["m"]["state"] == "cancelled" and r["capture_pct"] == 50, "Stop ends it, and nothing is changed")
        r = n.measure()
        m = r["m"]
        check(m["state"] == "no audio" and m["to_pct"] == -1 and "Nothing came from the receiver" in m["note"],
              "silence (a squelch that stays closed, no cable): refused, and the page says what to look at")

        # ---- the output level, by hand ----
        code, r = n.c.call("/admin/api/levels/test", {})
        check(r["ok"], "a test transmission is taken")
        time.sleep(3.2)
        code, r = n.c.call("/admin/api/levels/output", {"level_db": "-6"})
        check(r["ok"], "the transmit level is set to -6 dB")
        code, r = n.c.call("/admin/api/levels/output", {"playback_pct": "60"})
        time.sleep(0.4)
        code, r = n.c.call("/admin/api/levels")
        text = n.conf_text()
        check(r["tx_level_db"] == -6.0 and r["playback_pct"] == 60 and "\n[tx]\n" in text
              and "\nlevel_db      = -6.0\n" in text.split("[tx]")[1].split("[gate]")[0]
              and "\nplayback_pct  = 60\n" in text.split("[audio]")[1].split("[status]")[0],
              "both are saved in the configuration: [tx] level_db and [audio] playback_pct")
        for bad in ({"level_db": "21"}, {"level_db": "loud"}, {"playback_pct": "101"}, {"playback_pct": "7.5"}, {}):
            code, r = n.c.call("/admin/api/levels/output", bad)
            if r.get("ok") is not False:
                break
        else:
            bad = None
        check(bad is None, "a level out of range, or one that is not a number, is refused")
        code, r = n.c.call("/admin/api/levels/test", {})
        time.sleep(3.2)
        rec = n.stop()
        peaks = [max(abs(x) for x in rec.audio[int((a + 0.4) * 16000):int((a + 0.9) * 16000)]) for a, b in rec.bursts]
        check(len(rec.bursts) == 2 and all(1.8 < b - a < 3.2 for a, b in rec.bursts)
              and abs(20 * math.log10(peaks[1] / peaks[0]) + 6.0) < 0.3,
              "the change is on the air at once: the second test transmission is 6 dB under the first, without a restart")

        # ---- [audio] capture_auto: overs that keep clipping ----
        write_wav(f"{tmp}/hot.wav", [max(-1.0, min(1.0, x * 40 * right)) for x in talk[:int(1.2 * 16000)]])
        write_wav(f"{tmp}/fine.wav", [x * right for x in talk[:int(1.2 * 16000)]])
        hot, fine = f"{tmp}/hot.wav", f"{tmp}/fine.wav"
        overs = f"{fine},{hot},{hot},{hot},{hot}"     # each 1.2 s, with 3 s of closed squelch after it
        meter = "[siglev]\nmode = noise\nnoise_open_db = -30\nnoise_full_db = -60\n"
        n = Node(exe, tmp, "auto", overs, meter)
        n.at(15.4)                              # the third hot over has ended (14.8 s)
        log, text = open(n.log).read(), n.conf_text()
        to = 50
        for line in log.splitlines():
            if "input gain 50 -> " in line:
                to = int(line.split("input gain 50 -> ")[1].split()[0])
        got = wm8960_db(to) - wm8960_db(50)
        check("the input gain goes down by itself" in log and log.count("the input clipped in this over") == 3
              and "the input clipped on 3 of the last 10 overs" in log and to < 50 and -2.3 < got < -1.4,
              f"three overs that clip: the input gain goes down by itself, 50 to {to} ({got:+.2f} dB)")
        code, r = n.c.call("/admin/api/levels")
        check(f"\ncapture_pct   = {to}\n" in text and r["capture_pct"] == to,
              "...it is saved as [audio] capture_pct, and the Levels page shows it")
        def val(sec, key):
            body = text.split(f"[{sec}]")[1].split("\n[")[0]
            return float(body.split(f"\n{key}")[1].split("=")[1].split()[0])
        check(abs(val("gate", "min_level_db") - (-50 + got)) < 0.06 and abs(val("siglev", "noise_open_db") - (-30 + got)) < 0.06
              and abs(val("siglev", "noise_full_db") - (-60 + got)) < 0.06,
              f"...and what the receiver is judged by moved with it: [gate] min_level_db {val('gate', 'min_level_db')}, "
              f"[siglev] {val('siglev', 'noise_open_db')} / {val('siglev', 'noise_full_db')}")
        n.at(19.6)                              # ...and the fourth (19.0 s)
        log = open(n.log).read()
        n.stop()
        check(log.count("the input clipped in this over") == 4 and log.count("of the last 10 overs") == 1,
              "the fourth hot over: no second step (the count starts again, and at most one step in 10 minutes)")

        n = Node(exe, tmp, "manual", overs, "capture_auto = false")
        n.at(15.4)
        log, text = open(n.log).read(), n.conf_text()
        n.stop()
        check("the input clipped in this over" in log and "of the last 10 overs" not in log
              and "capture_pct   = 50 " in text and "goes down by itself" not in log,
              "[audio] capture_auto = false: the same overs, and the gain is left as it is")

        # quiet speech with a few clicks at full scale in it (or a squelch tail's
        # burst): the input is not too hot, and stays where it is
        sig = [x * right * 0.3 for x in talk[:int(1.2 * 16000)]]
        for at in (4000, 9000, 14000):
            for i in range(20):
                sig[at + i] = 1.0 if (i // 3) % 2 else -1.0
        write_wav(f"{tmp}/clicks.wav", sig)
        clicks = f"{tmp}/clicks.wav"
        n = Node(exe, tmp, "clicks", f"{clicks},{clicks},{clicks},{clicks}", meter)
        n.at(15.4)
        log, text = open(n.log).read(), n.conf_text()
        n.stop()
        check(log.count("the squelch tail, the input is not too hot") >= 3 and "the input clipped in this over" not in log
              and "of the last 10 overs" not in log and "capture_pct   = 50 " in text,
              "quiet speech with clicks at full scale in it: not counted as a hot over, the gain is left as it is")
    finally:
        for node in NODES:
            if node.proc.poll() is None:
                node.proc.kill()
    if failed:
        print(f"{failed} check(s) FAILED   (files kept in {tmp})")
        return 1
    shutil.rmtree(tmp, ignore_errors=True)
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
