#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""Advice to a station on the input ([advice]).

    python3 tests/advice.py ./subaudiotest ./tailchaser-duplex ./tailchaser-receiver ./tailchaser-transmitter

1. quiet: a station that clips, twice. The first over comes before the
   frequency was quiet long enough ([advice] quiet_s): nothing said. The
   second does: after the roger beep the repeater sends CLIP in Morse, once.
2. every_min: the station clips twice, each after enough quiet; it is told
   once, with the voice clip <dir>/advice-clip.wav at [advice] level_db.
3. low: eight overs at the usual level, then a station whose radio sends its
   callsign in a data frame, 15 dB quieter: "ON4TST LOW" in Morse.
4. split: the receive site hears a station that clips and sends its figures
   in the squelch message; the transmit site tells the station. A 6 s tone
   the receiver's gate keeps off is reported too, and is not a weak voice.
5. blocked: eight overs at the usual level, then 6 s of loud hiss (a weak
   signal: nothing to say), 6 s of a dead carrier (nothing) and a call whose voice is so weak under the noise
   that the gate keeps it off: told LOW ([advice] blocked_s). The program is
   started again: the usual level here comes back from its state file, and
   the weak call is told at once.

The programs run at the same time; about a minute and a half in all. Standard library only.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import math
import random

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from e2e_simplex import Checks, FS, Node, Recording, Reflector, Sa818, free_port, near, voice, write_wav  # noqa: E402

T0 = 1773490000 + 300          # not near a quarter: no identification, no announcement
CALL = "ON0TST"
KEY = "advice-link"
TONE = 3100.0


def goertzel_db(x, f):
    w = 2 * math.cos(2 * math.pi * f / FS)
    a = b = 0.0
    for v in x:
        a, b = v + w * a - b, a
    amp = math.sqrt(max(a * a + b * b - w * a * b, 0.0)) * 2 / max(len(x), 1)
    return 20 * math.log10(amp / math.sqrt(2) / 32768 + 1e-9)


def duplex_conf(ref, tmp, name, audio, advice, extra="", hang=1500, state=None):
    return f"""[reflector]
host = 127.0.0.1:{ref.port}
callsign = {CALL}
auth_key = e2e-secret
default_tg = 8
{f"pki_dir = {state}/pki" if state else ""}

[radio]
freq_rx = 431.200
freq_tx = 438.800

[tx]
delay_ms = 200
hang_ms = {hang}
timeout_s = 60

[ident]
callsign = {CALL}
interval_min = 0

[announce]
dir = {tmp}/say-{name}

[advice]
{advice}

[gate]
mode = on

[audio]
alsa_device = file:{audio}
tx_record = {tmp}/tx-{name}.wav

[status]
http_port = {free_port()}
bind = 127.0.0.1
{extra}"""


def told(log):
    return [l.split("[INF] ", 1)[-1] for l in log.splitlines() if "advice: told" in l]


def run_node(exe, tmp, name, conf, secs, out):
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret") if conf is None else None
    node = Node(exe, tmp, name, conf, T0, Sa818())
    try:
        time.sleep(secs)
    finally:
        rc = node.stop()
    out[name] = (rc, node.logtext())


def scenario_quiet(exe, tmp, wavs, check):
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    conf = duplex_conf(ref, tmp, "quiet", f"{wavs['clip']},pause:7000,{wavs['clip']},pause:5000",
                       "quiet_s = 4\nevery_min = 10")
    node = Node(exe, tmp, "quiet", conf, T0, Sa818())
    try:
        time.sleep(19)
        st = node.status()
    finally:
        rc = node.stop()
        ref.close()
    log = node.logtext()
    said = told(log)
    check("advice: a station that calls after 4 s of quiet is told" in log,
          "the node says at its start that it gives advice, and when")
    check(len(said) == 1 and "its audio clips — in Morse" in said[0],
          f"the first over came too soon after the start, the second after 4 s of quiet: told once  {said}")
    rec = Recording(f"{tmp}/tx-quiet.wav")
    b = rec.bursts
    text = rec.morse(b[-1][1] - 5.0, b[-1][1], 600, 24)[0] if b else ""
    check(len(b) == 2 and text.endswith("CLIP"),
          f"...CLIP in Morse at the end of the second transmission, after the beep  [{len(b)} transmissions, '{text}']")
    adv = st.get("advice", {})
    check(adv.get("enabled") is True and adv.get("count") == 1 and adv.get("kind") == "clip",
          f"status.json: advice {adv}")
    check(rc == 0, "clean exit (quiet)")


def scenario_every(exe, tmp, wavs, check):
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    os.makedirs(f"{tmp}/say-every", exist_ok=True)
    write_wav(f"{tmp}/say-every/advice-clip.wav",
              [0.05 * math.sin(2 * math.pi * TONE * i / FS) for i in range(int(1.5 * FS))])
    conf = duplex_conf(ref, tmp, "every", f"{wavs['clip']},pause:7000,{wavs['clip']},pause:5000",
                       "quiet_s = 0\nevery_min = 10\nlevel_db = -16")
    node = Node(exe, tmp, "every", conf, T0, Sa818())
    try:
        time.sleep(19)
    finally:
        rc = node.stop()
        ref.close()
    log = node.logtext()
    said = told(log)
    judged = [l for l in log.splitlines() if "its audio clips (" in l]
    check(len(said) == 1 and "with the voice clip" in said[0] and len(judged) == 1,
          f"two overs that clip, each after enough quiet: told once, with the voice clip ([advice] every_min)  {said}")
    rec = Recording(f"{tmp}/tx-every.wav")
    b = rec.bursts
    if b:
        s0, e0 = b[0]
        lv = max(goertzel_db(rec.audio[int(t * FS):int((t + 0.5) * FS)], TONE)
                 for t in [s0 + k * 0.25 for k in range(int((e0 - s0) / 0.25))])
        check(near(lv, -16, 2.0), f"...the clip, at [advice] level_db: {lv:.1f} dBFS (the file was at -29)")
    check(rc == 0, "clean exit (every_min)")


def scenario_low(exe, tmp, wavs, check):
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    overs = ",pause:800,".join([wavs["normal"]] * 8)
    conf = duplex_conf(ref, tmp, "low", f"{overs},pause:1500,{wavs['low_st']},pause:7000",
                       "quiet_s = 0", "\n[subaudio]\ninput = true\n", hang=300)
    node = Node(exe, tmp, "low", conf, T0, Sa818())
    try:
        time.sleep(63)
    finally:
        rc = node.stop()
        ref.close()
    log = node.logtext()
    said = told(log)
    why = [l for l in log.splitlines() if "its audio is too low (" in l]
    fine = [l.split("[INF] ", 1)[-1] for l in log.splitlines() if "nothing to say (" in l]
    check(len(fine) == 8 and "the usual level not known yet (0 of 8 overs)" in fine[0],
          f"the eight before it: judged, nothing to say, and the log says on what  [{fine[0] if fine else ''}]")
    check(len(said) == 1 and said[0].startswith("advice: told ON4TST that its audio is too low — in Morse"),
          f"eight overs at the usual level, then one 15 dB under it: told, by the callsign of its data frame  {said}")
    check(why and re.search(r"speech -\d+ dBFS, the usual here -\d+ dBFS", why[0]), f"...why  [{why[0][13:] if why else ''}]")
    rec = Recording(f"{tmp}/tx-low.wav")
    b = rec.bursts
    text = rec.morse(b[-1][1] - 7.0, b[-1][1], 600, 24)[0] if b else ""
    check(text.replace(" ", "").endswith("ON4TSTLOW"), f"...\"ON4TST LOW\" in Morse  ['{text}']")
    check(rc == 0, "clean exit (low)")


def scenario_blocked(exe, tmp, wavs, check):
    state = f"{tmp}/state-blocked"
    os.makedirs(f"{state}/pki", exist_ok=True)
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    overs = ",pause:800,".join([wavs["normal"]] * 8)
    conf = duplex_conf(ref, tmp, "blocked", f"{overs},pause:1500,{wavs['hiss']},pause:1500,{wavs['dead']},pause:1500,{wavs['weak']},pause:7000",
                       "quiet_s = 0", "\n[gate]\nhold_s = 0\n", hang=300, state=state)
    node = Node(exe, tmp, "blocked", conf, T0, Sa818())
    try:
        time.sleep(88)
    finally:
        rc = node.stop()
    log = node.logtext()
    lines = [l.split("[INF] ", 1)[-1] for l in log.splitlines() if "advice: the station on" in l]
    hiss = [l for l in lines if "6.0 s kept off" in l and "near silence" not in l]
    dead = [l for l in lines if "kept off: near silence" in l]
    check(dead and "nothing to say" in dead[0], f"6 s of a carrier with nothing on it: nothing to say  [{dead[0] if dead else ''}]")
    weak = [l for l in lines if "its audio is too low" in l and "kept off, a voice in it too weak to pass" in l]
    check(hiss and "nothing to say" in hiss[0],
          f"6 s of loud hiss the gate keeps off: a weak signal, nothing to say  [{hiss[0] if hiss else lines[-2:]}]")
    check(len(weak) == 1, f"a call the gate keeps off, its voice too weak to pass: too low  [{weak[0] if weak else lines[-1:]}]")
    said = told(log)
    rec = Recording(f"{tmp}/tx-blocked.wav")
    b = rec.bursts
    text = rec.morse(b[-1][1] - 5.0, b[-1][1], 600, 24)[0] if b else ""
    check(len(said) == 1 and text.endswith("LOW"), f"...LOW in Morse, on a transmission of its own  {said} ['{text}']")
    st = f"{state}/advice-duplex.state"
    saved = open(st).read() if os.path.exists(st) else ""
    check(saved.startswith("speech here ") and len(saved.split()) == 2 + 8,
          f"the usual level here is kept in the state directory  [{saved.strip()[:60]}]")
    check(rc == 0, "clean exit (blocked)")

    # started again: no overs heard yet, the usual level comes from the file
    conf = duplex_conf(ref, tmp, "blocked2", f"{wavs['weak']},pause:7000", "quiet_s = 0", hang=300, state=state)
    node = Node(exe, tmp, "blocked2", conf, T0, Sa818())
    try:
        time.sleep(17)
    finally:
        rc = node.stop()
        ref.close()
    log = node.logtext()
    check("advice: the usual levels of 1 receiver(s), from " in log, "started again: the usual level read back from the state file")
    check(len(told(log)) == 1 and "too low" in told(log)[0], f"...and the weak call is told at once  {told(log)}")
    check(rc == 0, "clean exit (blocked, again)")


def scenario_split(rx_exe, tx_exe, tmp, wavs, check):
    ref = Reflector(tmp, proto=2, auth_key="e2e-secret")
    port = free_port()
    rx_conf = f"""[uplink]
listen_port = {port}
auth_key = {KEY}

[radio]
freq_rx = 431.200

[gate]
mode = on

[audio]
alsa_device = file:{wavs['tone']},pause:5000,{wavs['clip']},pause:6000

[status]
http_port = {free_port()}
bind = 127.0.0.1
"""
    tx_conf = f"""[reflector]
host = 127.0.0.1:{ref.port}
callsign = {CALL}
auth_key = e2e-secret
default_tg = 8

[receiver]
host = 127.0.0.1:{port}
auth_key = {KEY}

[radio]
freq_tx = 438.800

[tx]
delay_ms = 200
hang_ms = 1500
timeout_s = 60

[ident]
callsign = {CALL}
interval_min = 0

[advice]
quiet_s = 2

[audio]
alsa_device = file:pause:1000
tx_record = {tmp}/tx-split.wav

[status]
http_port = {free_port()}
bind = 127.0.0.1
"""
    rx = Node(rx_exe, tmp, "split-rx", rx_conf, T0, Sa818())
    tx = Node(tx_exe, tmp, "split-tx", tx_conf, T0, Sa818())
    try:
        time.sleep(23)
    finally:
        rc_rx, rc_tx = rx.stop(), tx.stop()
        ref.close()
    rlog, tlog = rx.logtext(), tx.logtext()
    figs = re.findall(r"advice: the over's figures, for the repeater — (.*)", rlog)
    check(len(figs) == 2 and "voice=0" in figs[0] and "blocked=1" in figs[0] and "tone=1" in figs[0],
          f"6 s of tone the gate keeps off: its figures go to the repeater all the same  [{figs[0] if figs else 'nothing'}]")
    check("nothing to say (6.0 s kept off: a tone)" in tlog, "...where it is judged: a tone, not a weak voice")
    fig = figs[-1] if figs else ""
    check("voice=1" in fig and "clip=1" in fig,
          f"the receive site measures the over that clips and sends its figures  [{fig or 'nothing'}]")
    said = told(tlog)
    judged = "".join(l for l in tlog.splitlines() if "its audio clips (" in l)
    check(len(said) == 1 and "its audio clips" in said[0] and "speech at -7 dBFS" in judged
          and "receiver here" not in judged,
          f"the transmit site judges with them and tells the station  {said}")
    rec = Recording(f"{tmp}/tx-split.wav")
    b = rec.bursts
    text = rec.morse(b[-1][1] - 5.0, b[-1][1], 600, 24)[0] if b else ""
    check(text.endswith("CLIP"), f"...CLIP in Morse on its transmitter  ['{text}']")
    check(rc_rx == 0 and rc_tx == 0, "clean exit (split)")


def main():
    tool, duplex, receiver, transmitter = (os.path.abspath(a) for a in sys.argv[1:5])
    tmp = tempfile.mkdtemp(prefix="tailchaser-advice-")
    v = voice(2.0)
    top = max(abs(x) for x in v)
    # clips: the talker three times over full scale, cut off there
    write_wav(f"{tmp}/c.wav", [max(-0.999, min(0.999, x * 3.0 / top)) for x in v])
    write_wav(f"{tmp}/n.wav", [x * 0.4 / top for x in v])
    base = voice(4.0)
    tb = max(abs(x) for x in base)
    write_wav(f"{tmp}/talker.wav", [x * 0.4 / tb for x in base])
    # the low one: its radio sends ON4TST in a data frame under a voice 15 dB under the others
    subprocess.run([tool, "make", f"{tmp}/l.wav", "call=ON4TST", "mw=5000", "secs=9",
                    f"voice={tmp}/talker.wav", "level=-40"], check=True, capture_output=True)
    subprocess.run([sys.executable, "-c", f"""
import wave, struct
w = wave.open('{tmp}/l.wav'); n = w.getnframes(); x = struct.unpack('<%dh' % n, w.readframes(n)); w.close()
o = wave.open('{tmp}/l.wav', 'wb'); o.setnchannels(1); o.setsampwidth(2); o.setframerate(16000)
o.writeframes(struct.pack('<%dh' % n, *[int(v * 0.178) for v in x])); o.close()
"""], check=True)
    write_wav(f"{tmp}/t.wav", [0.3 * math.sin(2 * math.pi * 1000 * i / FS) for i in range(6 * FS)])
    rnd = random.Random(5)
    write_wav(f"{tmp}/h.wav", [rnd.gauss(0, 0.06) for _ in range(6 * FS)])          # hiss, -24 dBFS
    w = voice(8.0)
    wr = math.sqrt(sum(x * x for x in w) / len(w))
    # as on the air at ON0ORA-S: the gain so low that the voice detector finds next to no voice
    write_wav(f"{tmp}/w.wav", [x * 10 ** (-50 / 20) / wr + rnd.gauss(0, 10 ** (-38 / 20)) for x in w])
    write_wav(f"{tmp}/d.wav", [rnd.gauss(0, 10 ** (-60 / 20)) for _ in range(6 * FS)])  # a dead carrier
    wavs = {"dead": f"{tmp}/d.wav", "hiss": f"{tmp}/h.wav", "weak": f"{tmp}/w.wav", "tone": f"{tmp}/t.wav", "clip": f"{tmp}/c.wav", "normal": f"{tmp}/n.wav", "low_st": f"{tmp}/l.wav"}

    scen = [("1. quiet before the over", lambda c: scenario_quiet(duplex, tmp, wavs, c)),
            ("2. once in every_min, with the voice clip", lambda c: scenario_every(duplex, tmp, wavs, c)),
            ("3. too low, by the callsign of its data frame", lambda c: scenario_low(duplex, tmp, wavs, c)),
            ("4. a split repeater: the receive site measures", lambda c: scenario_split(receiver, transmitter, tmp, wavs, c)),
            ("5. kept off by the gate: a voice too weak to pass", lambda c: scenario_blocked(duplex, tmp, wavs, c))]
    checks = [Checks(t) for t, _ in scen]
    th = [threading.Thread(target=fn, args=(c,)) for (_, fn), c in zip(scen, checks)]
    for t in th: t.start()
    for t in th: t.join()
    failed = 0
    for c in checks:
        print(c.title)
        for l in c.lines:
            print(l)
        failed += c.failed
    if failed:
        print(f"{failed} check(s) FAILED   (files kept in {tmp})")
        return 1
    print("all checks passed")
    shutil.rmtree(tmp, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
