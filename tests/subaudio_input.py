#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""Test of a station's own data frame on a node's input (docs/SUBAUDIO-INPUT.md).

    python3 tests/subaudio_input.py ./subaudiotest ./tailchaser-duplex ./tailchaser-simplex \\
                                    ./tailchaser-receiver ./tailchaser-transmitter

A user's radio sends a frame under its voice: its callsign, what radio it is,
its firmware and its power. `subaudiotest make` makes such a transmission as a
node's receiver gives it: speech, the frame, a CTCSS tone, noise. The real
programs get it as their input ([audio] alsa_device = file:...).

1. tailchaser-duplex with [subaudio] enabled and input: the log line, the
   station in status.json while it talks and in the history after it, nothing
   for a station that sends no frame. On the transmitter: the repeater's own
   frames, every bit right, with the station's callsign in them from the
   moment it is known; no frame of the station.
2. tailchaser-duplex with input only, next to one with neither: without it the
   station's frame goes out with the repeated audio (that is what is being
   prevented), with it 262..298 Hz is empty.
3. tailchaser-simplex: a short frame (callsign and power) after a radio's own
   300 Hz high-pass, in noise; the over still reaches the talkgroup.
4. tailchaser-receiver: the log line and status.json.
5. tailchaser-receiver and tailchaser-transmitter: the receive site reads the
   frame and its link says so (in the squelch message's line of text,
   RemoteTrx 2.8). The transmit site logs it, shows it, has it in its history
   and on its status page, and names the station in its own frames.
6. The same with the link at RemoteTrx 2.7, which has no such line: the over
   is repeated as before and the transmit site knows nothing of the station.

In 1 and 5 the station also says where it is: every second frame is its
position (kind 1). The log line, `station.position` in status.json and in the
history, the link to a map on the status page, and the same at the transmit
site. In 3 and 4 it does not, and there is no position anywhere.

The programs run at the same time; about 45 s in all. Standard library only.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e_simplex import (Checks, Node, Recording, Reflector, Sa818, crypto_selftest,  # noqa: E402
                         free_port, voice, write_wav)
from subaudio import decode, within  # noqa: E402

T0 = 1773490000


def make(tool, out, **kv):
    subprocess.run([tool, "make", out] + [f"{k}={v}" for k, v in kv.items()], check=True)


def band(tool, path, lo, hi, t0, t1):
    out = subprocess.run([tool, "band", path, str(lo), str(hi), f"{t0:.2f}", f"{t1:.2f}"],
                         capture_output=True, text=True, check=True).stdout
    return float(out)


def talker(tmp):
    base = voice(4.0)
    top = max(abs(x) for x in base)
    write_wav(f"{tmp}/voice.wav", [x * 0.4 / top for x in base])
    return f"{tmp}/voice.wav"


LAT, LON = 51.21944, 2.89722
WHERE = re.compile(r"rx: station \S+ at \d")


def who_lines(log):
    """The log lines that say who the station is; those that say where are apart."""
    return [l for l in log.splitlines() if "rx: station " in l and not WHERE.search(l)]


def where_lines(log):
    return [l for l in log.splitlines() if WHERE.search(l)]


def is_here(p, t0, t1):
    """A position of status.json: the one that was sent, heard between t0 and t1 seconds after the start."""
    return (p is not None and abs(p["lat"] - LAT) < 2e-5 and abs(p["lon"] - LON) < 3e-5 and p["ambiguity"] == 0 and
            T0 + t0 <= p["heard"] <= T0 + t1)


def poll_station(node, until):
    """What status.json says of the station on the input, until `until` (seconds after the start)."""
    seen = []
    while time.monotonic() < node.t0 + until:
        try:
            seen.append(node.status()["station"])
        except OSError:
            pass
        time.sleep(0.4)
    return seen


def duplex_conf(ref, tmp, files, hp, subaudio, hang_ms):
    return f"""[reflector]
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
hang_ms = {hang_ms}
timeout_s = 60

[subaudio]
{subaudio}

[ident]
callsign = ON0TST
interval_min = 0

[gate]
mode = on

[audio]
alsa_device = file:{files}
tx_record = {tmp}/tx.wav

[status]
http_port = {hp}
bind = 127.0.0.1
"""


def scenario_duplex(tool, exe, tmp, check):
    v = talker(tmp)
    # a PortaRF of 5 W: the frame 30 dB under full level, a 131.8 Hz tone, some noise
    make(tool, f"{tmp}/st.wav", call="ON4XXX", mw=5000, type=1, fw="1.2.3", lat=LAT, lon=LON, secs=14, voice=v,
         ctcss=131.8, ctcssdb=-22, noise=-50)
    make(tool, f"{tmp}/plain.wav", data=0, secs=4, voice=v, ctcss=131.8, ctcssdb=-22, noise=-50)
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    conf = duplex_conf(ref, tmp, f"pause:2000,{tmp}/st.wav,pause:9000,{tmp}/plain.wav,pause:20000", free_port(),
                       "enabled = true\nlevel_db = -30\ninput = true", 6500)
    node = Node(exe, tmp, "duplex", conf, T0, Sa818())
    try:
        seen = poll_station(node, 16.5)
        time.sleep(max(0.0, node.t0 + 24.0 - time.monotonic()))
        between = node.status()
        time.sleep(max(0.0, node.t0 + 38.5 - time.monotonic()))
        after = node.status()
        page = node.page().decode()
    finally:
        rc = node.stop()
        ref.close()
    check(rc == 0, f"clean exit on SIGTERM (exit code {rc})")
    log = node.logtext()
    check("subaudio: listening for a station's own data frame" in log, "the log says the input is listened to")
    said = who_lines(log)
    at = where_lines(log)
    check(len(at) == 1 and "rx: station ON4XXX at 51.21944 N, 2.89721 E (its data frame, at -3" in at[0],
          f"one log line for where it is: {at}")
    check(len(said) == 1 and "rx: station ON4XXX — PortaRF, firmware 1.2.3, 5 W (its data frame, at -3" in said[0]
          and "0 bits put right" in said[0], f"one log line for the over: {said}")
    live = seen[next((i for i, s in enumerate(seen) if s["decode"]), len(seen)):]    # from the first status the node made
    check(live and all(s["decode"] for s in live) and live[0]["call"] == "" and live[0]["power_w"] == 0,
          f"status.json: listening, and nobody known before the first frame ({seen[:2]})")
    known = [s for s in seen if s["call"]]
    check(len(known) >= 8 and all(s["call"] == "ON4XXX" and s["radio"] == "PortaRF" and s["type"] == 1 and
                                  s["firmware"] == "1.2.3" and s["power_w"] == 5 for s in known) and
          known[-1]["frames"] == 2 and -31.5 < known[-1]["level_db"] < -28.5,
          f"status.json while it talks: ON4XXX, PortaRF, 1.2.3, 5 W, two frames at -30 dBFS ({known[-1:]})")
    check(known and "position" not in known[0] and is_here(known[-1].get("position"), 10, 18) and
          sum("position" in s for s in known) >= 3,
          f"its position: not before its second frame, then {LAT} N {LON} E with the time it was heard")
    h = between["history"]
    check(len(h) == 1 and is_here(h[0].get("station", {}).get("position"), 10, 18),
          "the history keeps the position with the station")
    check('function pos(s)' in page and 'https://www.openstreetmap.org/?mlat=' in page and
          "pos(d.station)" in page and "pos(o.station)" in page and
          not re.search(r"<(script|link|img|iframe)[^>]*(src|href)=[\"']?https?:", page),
          "the status page links the position to a map, and loads nothing from outside itself")
    check(between["station"]["call"] == "" and len(h) == 1 and h[0].get("station", {}).get("call") == "ON4XXX" and
          h[0]["station"]["radio"] == "PortaRF" and h[0]["station"]["firmware"] == "1.2.3" and
          h[0]["station"]["power_w"] == 5 and h[0]["station"]["frames"] == 2 and h[0]["pass"] == "speech",
          f"after the over: nobody on the input, and the station in the history ({h[:1]})")
    h = after["history"]
    check(len(h) == 2 and "station" not in h[0] and h[1].get("station", {}).get("call") == "ON4XXX" and
          after["station"]["total_frames"] == 2,
          "a station that sends no frame: an over as before, no station in the history")
    rec = Recording(f"{tmp}/tx.wav")
    b = rec.bursts
    if not check(len(b) == 2, f"two transmissions (got {len(b)}: {b})"):
        return
    frames = decode(tool, f"{tmp}/tx.wav")
    one, two = within(frames, b[0]), within(frames, b[1])
    check(len(one) >= 3 and len(two) >= 1 and all(f.get("kind") != "station" and f["call"] == "ON0TST" and
                                                 f["tg"] == "8" and f["flags"] == "---P" for f in one + two),
          f"on the transmitter: the repeater's own frames only, none of the station's ({len(one)} and {len(two)})")
    check(all(f["mended"] == "0" for fr in (one, two) for f in fr[:-1]),
          "no bit of them was wrong, but at the end of a transmission")
    who = [f["remote"] for f in one]
    check(who[0] == "-" and who[-1] == "ON4XXX" and who.count("ON4XXX") >= 2 and
          who == sorted(who, key=lambda r: r != "-"),
          f"the repeater's frames name the station from the moment it is known, in the tail too ({who})")
    check(all(f["remote"] == "-" for f in two), "and nobody for the station that did not say")


def scenario_through(tool, exe, tmp, check):
    """The same over through a repeater that takes the frame off, and through one that does not."""
    v = talker(tmp)
    make(tool, f"{tmp}/st.wav", call="ON4XXX", mw=5000, type=1, fw="1.2.3", secs=11, voice=v, noise=-55)
    got = {}
    for name, sub in (("with", "input = true"), ("without", "enabled = false")):
        os.mkdir(f"{tmp}/{name}")
        ref = Reflector(f"{tmp}/{name}", proto=2, auth_key="e2e-secret")
        conf = duplex_conf(ref, f"{tmp}/{name}", f"pause:1000,{tmp}/st.wav,pause:9000", free_port(), sub, 1000)
        got[name] = (Node(exe, f"{tmp}/{name}", "duplex", conf, T0, Sa818()), ref)
    time.sleep(16.0)
    st = {}
    for name, (node, ref) in got.items():
        st[name] = node.status()
        rc = node.stop()
        ref.close()
        check(rc == 0, f"{name} [subaudio] input: clean exit on SIGTERM (exit code {rc})")
    res = {}
    for name, (node, _) in got.items():
        rec = Recording(f"{tmp}/{name}/tx.wav")
        if not check(len(rec.bursts) == 1, f"{name}: one transmission (got {rec.bursts})"):
            return
        s, e = rec.bursts[0]
        frames = within(decode(tool, f"{tmp}/{name}/tx.wav"), (s, e))
        res[name] = (band(tool, f"{tmp}/{name}/tx.wav", 262, 298, s + 1.0, s + 10.0),
                     band(tool, f"{tmp}/{name}/tx.wav", 400, 3000, s + 1.0, s + 10.0),
                     [f for f in frames if f.get("kind") == "station"], node.logtext())
    lo, hi, frames, log = res["without"]
    check(len(frames) >= 1 and frames[0]["call"] == "ON4XXX" and "rx: station" not in log and
          not st["without"]["station"]["decode"] and "station" not in st["without"]["history"][0],
          f"without it: the station's frame goes out again with the repeated audio ({len(frames)} frames, "
          f"{lo:.1f} dBFS in 262..298 Hz), and the node says nothing of it")
    lo2, hi2, frames2, log2 = res["with"]
    check(len(frames2) == 0 and lo - lo2 > 30 and abs(hi - hi2) < 1.5 and "rx: station ON4XXX" in log2 and
          st["with"]["history"][0].get("station", {}).get("call") == "ON4XXX",
          f"with it: no frame on the transmitter, {lo2:.1f} dBFS in 262..298 Hz ({lo - lo2:.0f} dB less), "
          f"the voice as loud ({hi2:.1f} against {hi:.1f} dBFS in 400..3000 Hz), and the station known")


def scenario_simplex(tool, exe, tmp, check):
    v = talker(tmp)
    # the short frame, weak: after a radio's 300 Hz high-pass, noise 12 dB under it in its own band
    make(tool, f"{tmp}/st.wav", call="ON6URE/P", mw=500, secs=9, voice=v, level=-32, noise=-21, speaker=1)
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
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
delay_ms = 300
hang_ms = 1000
timeout_s = 60

[subaudio]
input = true

[ident]
callsign = ON0TST
interval_min = 0

[gate]
mode = off

[audio]
alsa_device = file:pause:1000,{tmp}/st.wav,pause:9000
tx_record = {tmp}/tx.wav

[status]
http_port = {hp}
bind = 127.0.0.1
"""
    node = Node(exe, tmp, "simplex", conf, T0, Sa818())
    try:
        a0 = ref.wait("audio", 8)
        fl = ref.wait("flush", 14, start=a0[0]) if a0 else None
        n = len(ref.all("audio", a0[0], fl[0])) if fl else 0
        check(n > 350, f"the over reaches the talkgroup ({n * 0.02:.2f} s)")
        time.sleep(1.0)
        st = node.status()
    finally:
        rc = node.stop()
        ref.close()
    check(rc == 0, f"clean exit on SIGTERM (exit code {rc})")
    said = [l for l in node.logtext().splitlines() if "rx: station " in l]
    check(len(said) == 1 and "rx: station ON6URE/P — 0.5 W (its data frame" in said[0], f"the log line: {said}")
    s = st["history"][0].get("station", {}) if st["history"] else {}
    check(s.get("call") == "ON6URE/P" and s["power_w"] == 0.5 and s["radio"] == "" and s["firmware"] == "" and
          s["type"] == 0 and s["frames"] >= 1, f"status.json, the history: ON6URE/P, 0.5 W, nothing else ({s})")


def scenario_split(tool, rx_exe, tx_exe, tmp, check, minor):
    """A receive site and a transmit site: the station goes over the link (RemoteTrx 2.8), or not (2.7)."""
    v = talker(tmp)
    secs = 14 if minor == 8 else 8
    where = {"lat": LAT, "lon": LON} if minor == 8 else {}
    make(tool, f"{tmp}/st.wav", call="ON4XXX", mw=5000, type=1, fw="1.2.3", secs=secs, voice=v,
         ctcss=131.8, ctcssdb=-22, noise=-50, **where)
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    port, hp_rx, hp_tx = free_port(), free_port(), free_port()
    rx_conf = f"""[uplink]
listen_port = {port}
auth_key = a-link-key
proto_minor = {minor}

[radio]
freq_rx = 431.200
ctcss_rx = 131.8

[subaudio]
input = true

[gate]
mode = on

[audio]
alsa_device = file:pause:3000,{tmp}/st.wav,pause:20000

[status]
http_port = {hp_rx}
bind = 127.0.0.1
"""
    tx_conf = f"""[reflector]
host = 127.0.0.1:{ref.port}
callsign = ON0TST
auth_key = e2e-secret
default_tg = 8

[receiver]
host = 127.0.0.1:{port}
auth_key = a-link-key
status_port = {hp_rx}

[radio]
freq_tx = 438.800
bandwidth = narrow
ctcss_tx = 131.8

[tx]
delay_ms = 200
hang_ms = 6500
timeout_s = 60

[subaudio]
enabled = true

[ident]
callsign = ON0TST
interval_min = 0

[audio]
alsa_device = file:pause:1000
tx_record = {tmp}/tx.wav

[status]
http_port = {hp_tx}
bind = 127.0.0.1
"""
    rx = Node(rx_exe, tmp, "receiver", rx_conf, T0, Sa818())
    tx = Node(tx_exe, tmp, "transmitter", tx_conf, T0, Sa818())
    try:
        seen = poll_station(tx, 4.0 + secs + 0.5)
        time.sleep(max(0.0, tx.t0 + 4.0 + secs + 8.5 - time.monotonic()))
        after = tx.status()
        page = tx.page().decode()
    finally:
        rc_tx, rc_rx = tx.stop(), rx.stop()
        ref.close()
    check(rc_tx == 0 and rc_rx == 0, f"clean exit on SIGTERM (exit codes {rc_tx}, {rc_rx})")
    check(after["receiver"]["proto"] == f"2.{minor}", f"the link runs RemoteTrx 2.{minor}")
    at_rx = who_lines(rx.logtext())
    check(len(at_rx) == 1 and "rx: station ON4XXX — PortaRF, firmware 1.2.3, 5 W (its data frame, at -3" in at_rx[0],
          f"the receive site reads the frame: {at_rx}")
    at_tx = who_lines(tx.logtext())
    known = [s for s in seen if s["call"]]
    h = after["history"]
    over = [l for l in tx.logtext().splitlines() if "rx: " in l and " s from " in l]
    rec = Recording(f"{tmp}/tx.wav")
    if not check(len(rec.bursts) == 1 and len(over) == 1 and len(h) == 1,
                 f"one over, repeated ({rec.bursts}, {over})"):
        return
    frames = within(decode(tool, f"{tmp}/tx.wav"), rec.bursts[0])
    mine = all(f.get("kind") != "station" and f["call"] == "ON0TST" and f["flags"] == "---P" for f in frames)
    who = [f["remote"] for f in frames]
    if minor == 8:
        check(len(at_tx) == 1 and "rx: station ON4XXX — PortaRF, firmware 1.2.3, 5 W (its data frame, heard by" in at_tx[0],
              f"the transmit site learns it over the link, one log line: {at_tx}")
        check(len(known) >= 8 and all(s["call"] == "ON4XXX" and s["radio"] == "PortaRF" and s["firmware"] == "1.2.3" and
                                      s["power_w"] == 5 and s["decode"] for s in known) and known[-1]["frames"] == 2,
              f"its status.json while the station talks ({known[-1:]})")
        s = h[0].get("station", {})
        check(after["station"]["call"] == "" and s.get("call") == "ON4XXX" and s["radio"] == "PortaRF" and
              s["firmware"] == "1.2.3" and s["power_w"] == 5 and s["frames"] == 2 and
              after["remote_receiver"]["history"][0]["station"]["call"] == "ON4XXX",
              f"after the over: its history has the station, and so has the receive site's ({s})")
        check(len(frames) >= 3 and mine and who[0] == "-" and who[-1] == "ON4XXX" and who.count("ON4XXX") >= 2,
              f"its own frames name the station from the moment it is known, and carry none of the station's ({who})")
        check("<th>Station</th>" in page and "stn(d.station)" in page and "stn(o.station)" in page,
              "the status page has the station: next to the receiver, and a column in what was heard")
        w_rx, w_tx = where_lines(rx.logtext()), where_lines(tx.logtext())
        check(len(w_rx) == 1 and len(w_tx) == 1 and
              "rx: station ON4XXX at 51.21944 N, 2.89721 E (its data frame, heard by" in w_tx[0],
              f"where it is: read at the receive site, and the transmit site learns it over the link ({w_tx})")
        check("position" not in known[0] and is_here(known[-1].get("position"), 11, 19) and
              is_here(s.get("position"), 11, 19) and
              is_here(after["remote_receiver"]["history"][0]["station"].get("position"), 11, 19),
              f"the transmit site's status.json and history have the position ({known[-1].get('position')})")
    else:
        check(not at_tx and not where_lines(tx.logtext()) and not known and "station" not in h[0] and
              not after["station"]["decode"],
              "at 2.7 the link has no place for it: the transmit site says nothing of the station")
        check(len(frames) >= 1 and mine and all(r == "-" for r in who),
              f"the over is repeated as before, with the transmit site's own frames ({who})")
        check(after["remote_receiver"]["history"][0].get("station", {}).get("call") == "ON4XXX",
              "the receive site's own status still has it")


def scenario_receiver(tool, exe, tmp, check):
    v = talker(tmp)
    make(tool, f"{tmp}/st.wav", call="OR7F-9", mw=25000, type=2, fw="24.11.3", secs=7, voice=v,
         ctcss=254.1, ctcssdb=-18, noise=-40)
    hp = free_port()
    conf = f"""[uplink]
listen_port = {free_port()}
auth_key = a-link-key

[radio]
freq_rx = 431.200
ctcss_rx = 131.8

[subaudio]
input = true

[gate]
mode = on

[audio]
alsa_device = file:pause:1000,{tmp}/st.wav,pause:9000

[status]
http_port = {hp}
bind = 127.0.0.1
"""
    node = Node(exe, tmp, "receiver", conf, T0, Sa818())
    try:
        seen = poll_station(node, 8.5)
        time.sleep(max(0.0, node.t0 + 11.0 - time.monotonic()))
        st = node.status()
    finally:
        rc = node.stop()
    check(rc == 0, f"clean exit on SIGTERM (exit code {rc})")
    said = [l for l in node.logtext().splitlines() if "rx: station " in l]
    check(len(said) == 1 and "rx: station OR7F-9 — SmartSPOT, firmware 24.11.3, 25 W (its data frame" in said[0],
          f"the log line, next to a 254.1 Hz tone 12 dB over the data: {said}")
    known = [s for s in seen if s["call"]]
    check(len(known) >= 2 and known[-1]["call"] == "OR7F-9" and known[-1]["power_w"] == 25 and
          known[-1]["radio"] == "SmartSPOT", f"status.json while it talks ({known[-1:]})")
    s = st["history"][0].get("station", {}) if st["history"] else {}
    check(s.get("call") == "OR7F-9" and s["firmware"] == "24.11.3" and s["type"] == 2,
          f"status.json, the history ({s})")
    check(known and all("position" not in k for k in known) and "position" not in s and
          not where_lines(node.logtext()), "a station that does not say where it is: no position anywhere")


def main():
    args = sys.argv[1:]
    tool = args[0] if len(args) > 0 else "./subaudiotest"
    duplex = args[1] if len(args) > 1 else "./tailchaser-duplex"
    simplex = args[2] if len(args) > 2 else "./tailchaser-simplex"
    receiver = args[3] if len(args) > 3 else "./tailchaser-receiver"
    transmitter = args[4] if len(args) > 4 else "./tailchaser-transmitter"
    failed = 0
    crypto_selftest()
    tmp = tempfile.mkdtemp(prefix="tailchaser-subaudio-input-")
    runs = []
    for title, fn, sub in (
            ("a station's data frame on the input of tailchaser-duplex",
             lambda d, c: scenario_duplex(tool, duplex, d, c), "duplex"),
            ("the frame is not repeated",
             lambda d, c: scenario_through(tool, duplex, d, c), "through"),
            ("a station's data frame on tailchaser-simplex",
             lambda d, c: scenario_simplex(tool, simplex, d, c), "simplex"),
            ("a station's data frame on tailchaser-receiver",
             lambda d, c: scenario_receiver(tool, receiver, d, c), "receiver"),
            ("a receive site tells its transmit site (RemoteTrx 2.8)",
             lambda d, c: scenario_split(tool, receiver, transmitter, d, c, 8), "split"),
            ("a link at RemoteTrx 2.7: as before",
             lambda d, c: scenario_split(tool, receiver, transmitter, d, c, 7), "split27")):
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
            for name in (f"{sub}/{sub}.log", f"{sub}/with/duplex.log", f"{sub}/receiver.log", f"{sub}/transmitter.log"):
                try:
                    print(open(f"{tmp}/{name}").read()[-3000:])
                except OSError:
                    pass
    if failed:
        print(f"subaudio input: {failed} failed — files kept in {tmp}")
        return 1
    shutil.rmtree(tmp, ignore_errors=True)
    print("subaudio input: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
