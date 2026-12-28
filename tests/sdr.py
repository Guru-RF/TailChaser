#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""tailchaser-sdrreceiver against stand-ins for the four kinds of web SDR.

    python3 tests/sdr.py ./tailchaser-sdrreceiver ./opuspkt

Each stand-in speaks its protocol and sends the same thing: FM hiss, then
3 s of a quieted carrier with a tone on it, then hiss again. The receiver has
to find the channel, open its squelch for the carrier and only for it.

OpenWebRX also sends its waterfall (ADPCM, as it does): during the carrier a
signal 9 bins wide in the channel, which the receiver measures for [advice].
"""
import base64
import hashlib
import json
import math
import random
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

failed = 0
FREQ = 431.2e6


def check(ok, what):
    global failed
    print(f"  {'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        failed += 1


def programme(rate):
    """6 s of hiss, 3 s of carrier with a 1 kHz tone, hiss — for ever. Blocks of 20 ms."""
    rnd = random.Random(1)
    n, t = rate // 50, 0
    while True:
        sec = (t / rate) % 12.0
        if 6.0 <= sec < 9.0:
            blk = [int(6000 * math.sin(2 * math.pi * 1000 * (t + i) / rate) + rnd.gauss(0, 12)) for i in range(n)]
        else:
            blk = [max(-32768, min(32767, int(rnd.gauss(0, 5000)))) for _ in range(n)]
        t += n
        yield blk


class Ws:
    """The server side of one websocket."""

    def __init__(self, sock, head):
        self.s, self.buf = sock, b""
        key = [l.split(":", 1)[1].strip() for l in head.split("\r\n") if l.lower().startswith("sec-websocket-key")][0]
        acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        sock.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     f"Sec-WebSocket-Accept: {acc}\r\n\r\n".encode())
        self.lock = threading.Lock()

    def send(self, payload, binary=False):
        if isinstance(payload, str):
            payload = payload.encode()
        n = len(payload)
        hdr = bytes([0x82 if binary else 0x81]) + (bytes([n]) if n < 126 else b"\x7e" + struct.pack("!H", n))
        with self.lock:
            self.s.sendall(hdr + payload)

    def recv(self, timeout):
        """A text message, or None."""
        self.s.settimeout(timeout)
        try:
            while True:
                if len(self.buf) >= 2:
                    ln, off = self.buf[1] & 127, 2
                    if ln == 126 and len(self.buf) >= 4:
                        ln, off = struct.unpack("!H", self.buf[2:4])[0], 4
                    if len(self.buf) >= off + 4 + ln and ln != 126 or (off == 4 and len(self.buf) >= off + 4 + ln):
                        mask, body = self.buf[off:off + 4], self.buf[off + 4:off + 4 + ln]
                        op = self.buf[0] & 15
                        self.buf = self.buf[off + 4 + ln:]
                        if op == 8:
                            raise ConnectionError
                        if op == 1:
                            return bytes(c ^ mask[i % 4] for i, c in enumerate(body)).decode()
                        continue
                chunk = self.s.recv(4096)
                if not chunk:
                    raise ConnectionError
                self.buf += chunk
        except socket.timeout:
            return None


class Server:
    def __init__(self, handler):
        self.sock = socket.socket()
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
        self.handler, self.said, self.heads, self.widths = handler, [], [], []
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            c, _ = self.sock.accept()
            threading.Thread(target=self.one, args=(c,), daemon=True).start()

    def one(self, c):
        try:
            data = b""
            while b"\r\n\r\n" not in data:
                chunk = c.recv(4096)
                if not chunk:
                    return
                data += chunk
            head, rest = data.split(b"\r\n\r\n", 1)
            head = head.decode()
            self.heads.append(head)
            self.handler(self, c, head, rest)
        except (ConnectionError, OSError):
            pass
        finally:
            c.close()


def pump(srv, ws, rate, frame, on_text=None):
    """Real time: a block every 20 ms, and whatever the client says in between."""
    t0, k = time.monotonic(), 0
    for blk in programme(rate):
        ws.send(frame(blk), binary=True)
        k += 1
        while True:
            left = t0 + k * 0.02 - time.monotonic()
            m = ws.recv(max(0.001, left))
            if m is not None:
                srv.said.append(m)
                if on_text:
                    on_text(m)
            if left <= 0:
                break


ADPCM_STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73,
              80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
              544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499,
              2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
              12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
ADPCM_ADJ = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


def adpcm(samples):
    """IMA ADPCM as csdr compresses the FFT: no SYNC, low nibble first."""
    idx = prev = 0
    codes = []
    for x in samples:
        step, diff = ADPCM_STEP[idx], x - prev
        code = 8 if diff < 0 else 0
        diff = abs(diff)
        if diff >= step: code |= 4; diff -= step
        if diff >= step >> 1: code |= 2; diff -= step >> 1
        if diff >= step >> 2: code |= 1
        d = step >> 3
        if code & 1: d += step >> 2
        if code & 2: d += step >> 1
        if code & 4: d += step
        prev = max(-32768, min(32767, prev - d if code & 8 else prev + d))
        idx = max(0, min(88, idx + ADPCM_ADJ[code]))
        codes.append(code)
    if len(codes) % 2:
        codes.append(0)
    return bytes(codes[i] | (codes[i + 1] << 4) for i in range(0, len(codes), 2))


def unadpcm(data):
    idx = prev = 0
    out = []
    for b in data:
        for code in (b & 15, b >> 4):
            step = ADPCM_STEP[idx]
            d = step >> 3
            if code & 1: d += step >> 2
            if code & 2: d += step >> 1
            if code & 4: d += step
            prev = max(-32768, min(32767, prev - d if code & 8 else prev + d))
            idx = max(0, min(88, idx + ADPCM_ADJ[code]))
            out.append(prev)
    return out


FFT_SIZE, FFT_SPAN, FFT_CENTRE = 2048, 2400000, 432000000
K0 = round((FREQ - (FFT_CENTRE - FFT_SPAN / 2)) / (FFT_SPAN / FFT_SIZE))


def width_of(frame):
    """What the receiver should make of a frame: as it decodes and measures it."""
    db = [v / 100 for v in unadpcm(frame[1:])[10:10 + FFT_SIZE]]
    floor = sorted(db)[len(db) // 2]
    near = math.ceil(6000 / (FFT_SPAN / FFT_SIZE))
    far = math.ceil(15000 / (FFT_SPAN / FFT_SIZE))
    pk = max(range(K0 - near, K0 + near + 1), key=lambda k: (db[k], -abs(k - K0)))
    thr = max(db[pk] - 20, floor + 6)
    lo = hi = pk
    while lo - 1 >= K0 - far and db[lo - 1] >= thr: lo -= 1
    while hi + 1 <= K0 + far and db[hi + 1] >= thr: hi += 1
    return (hi - lo + 1) * FFT_SPAN / FFT_SIZE


SKIRT = [-40, -41, -43, -46, -50, -58, -70, -82]       # an FM signal: from its middle outwards


def waterfall(carrier, rnd):
    """One frame: the noise floor at -90 dB, and during the carrier a signal in our channel."""
    db = [-90 + rnd.uniform(-1, 1) for _ in range(FFT_SIZE)]
    if carrier:
        for d, v in enumerate(SKIRT):
            db[K0 - d] = db[K0 + d] = v
    return b"\x01" + adpcm([0] * 10 + [int(v * 100) for v in db])


def openwebrx(srv, c, head, rest):
    ws = Ws(c, head)
    ws.send("CLIENT DE SERVER server=openwebrx version=v1.2.2")
    profiles = [{"id": "hf|40m", "name": "40m"}, {"id": "vhf|2m", "name": "2m"}, {"id": "uhf|70cm-high", "name": "70cm-high"}]
    # this connection starts on the HF device; the UHF one is on 70 cm
    ws.send(json.dumps({"type": "config", "value": {"center_freq": 7100000, "samp_rate": 384000, "sdr_id": "hf",
                                                    "profile_id": "40m", "audio_compression": "none"}}))
    ws.send(json.dumps({"type": "profiles", "value": profiles}))
    started = False
    while not started:
        m = ws.recv(10)
        if m is None:
            return
        srv.said.append(m)
        if m.startswith("{"):
            j = json.loads(m)
            if j.get("type") == "setsdr":
                dev = j["params"]["sdr"]
                cf = {"hf": (7100000, "40m"), "vhf": (145000000, "2m"), "uhf": (432000000, "70cm-high")}[dev]
                ws.send(json.dumps({"type": "config", "value": {"center_freq": cf[0], "samp_rate": 2400000,
                                                                "sdr_id": dev, "profile_id": cf[1],
                                                                "fft_size": FFT_SIZE, "fft_compression": "adpcm"}}))
            started = j.get("type") == "dspcontrol" and j.get("action") == "start"
    ws.send(json.dumps({"type": "smeter", "value": 1e-7}))
    rnd, n = random.Random(3), [0]

    def frame(b):
        n[0] += 1
        if n[0] % 25 == 0:                      # the waterfall, twice a second
            f = waterfall(6.0 <= (n[0] * 0.02) % 12.0 < 9.0, rnd)
            if 6.0 <= (n[0] * 0.02) % 12.0 < 9.0:
                srv.widths.append(width_of(f))
            ws.send(f, binary=True)
        return b"\x02" + struct.pack(f"<{len(b)}h", *b)
    pump(srv, ws, 12000, frame)


def kiwi(srv, c, head, rest):
    ws = Ws(c, head)
    stage = 0
    while stage < 2:
        m = ws.recv(10)
        if m is None:
            return
        srv.said.append(m)
        if m.startswith("SET auth"):
            ws.send(b"MSG freq_offset=0.000", binary=True)
            ws.send(b"MSG audio_init=0 audio_rate=12000", binary=True)
        elif m.startswith("SET AR OK"):
            ws.send(b"MSG sample_rate=11998.900", binary=True)
            stage = 1
        elif m.startswith("SET mod="):
            stage = 2
    seq = [0]

    def frame(b):
        seq[0] += 1
        return b"SND" + bytes([0]) + struct.pack("<I", seq[0]) + struct.pack(">H", 570) + struct.pack(f">{len(b)}h", *b)
    pump(srv, ws, 12000, frame)


def make_uber(opuspkt):
    raw = b"".join(struct.pack(f"<{len(b)}h", *b) for b, _ in zip(programme(24000), range(600)))
    out = subprocess.run([opuspkt, "24000"], input=raw, stdout=subprocess.PIPE, check=True).stdout
    pkts, i = [], 0
    while i + 2 <= len(out):
        n = out[i] | (out[i + 1] << 8)
        pkts.append(out[i + 2:i + 2 + n])
        i += 2 + n

    def uber(srv, c, head, rest):
        if head.startswith("POST /connection"):
            n = int([l.split(":")[1] for l in head.split("\r\n") if l.lower().startswith("content-length")][0])
            while len(rest) < n:
                rest += c.recv(4096)
            srv.said.append("POST " + rest.decode())
            body = json.dumps({"allowed": True, "session_timeout": 0, "max_session_time": 3600}).replace(" ", "")
            c.sendall(f"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {len(body)}\r\n"
                      f"Connection: close\r\n\r\n{body}".encode())
            return
        ws = Ws(c, head)
        t0, k = time.monotonic(), 0
        while True:
            p = pkts[k % len(pkts)]
            ws.send(struct.pack("<QIBff", int(time.time() * 1e9), 24000, 1, -40.0, -90.0) + p, binary=True)
            k += 1
            while True:
                left = t0 + k * 0.02 - time.monotonic()
                m = ws.recv(max(0.001, left))
                if m is not None:
                    srv.said.append(m)
                    if '"ping"' in m:
                        ws.send('{"type":"pong"}')
                if left <= 0:
                    break
    return uber


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def run(exe, kind, srv, tmp):
    hp = free_port()
    conf = f"{tmp}/{kind}.conf"
    with open(conf, "w") as f:
        f.write(f"""[sdr]
type = {kind}
url = http://127.0.0.1:{srv.port}
freq = 431.200
profile = 70cm
buffer_ms = 200
[uplink]
listen_port = {free_port()}
auth_key = k
[gate]
mode = off
[status]
http_port = {hp}
bind = 127.0.0.1
admin = false
""")
    log = open(f"{tmp}/{kind}.log", "w")
    proc = subprocess.Popen([exe, "-c", conf], stderr=log)
    seen, t0 = [], time.monotonic()
    try:
        while time.monotonic() - t0 < 14.5:
            time.sleep(0.1)
            try:
                st = json.load(urllib.request.urlopen(f"http://127.0.0.1:{hp}/status.json", timeout=1))
            except OSError:
                continue
            seen.append((time.monotonic() - t0, st))
    finally:
        proc.terminate()
        proc.wait(timeout=5)
    return seen, open(f"{tmp}/{kind}.log").read()


def judge(kind, seen, log):
    check(any(s["sdr"]["listening"] for _, s in seen), f"{kind}: it connects and listens ({seen[-1][1]['sdr']['state'] if seen else 'no status'})")
    opens = [t for t, s in seen if s["gate"]["cos"]]
    dur = opens[-1] - opens[0] if opens else 0.0
    spans = sum(1 for (_, a), (_, b) in zip(seen, seen[1:]) if b["gate"]["cos"] and not a["gate"]["cos"])
    check(spans == 1 and 2.5 <= dur <= 3.4, f"{kind}: the squelch opens once, for the carrier ({dur:.1f} s of 3.0, {spans} time(s))")
    lev = max((s["gate"]["rssi"] for _, s in seen if s["gate"]["cos"]), default=-1)
    check(lev >= 80, f"{kind}: a full-quieting signal is reported as strong (signal {lev} of 100)")
    check(seen and seen[-1][1]["sdr"]["underruns"] <= 1 and abs(seen[-1][1]["sdr"]["rate"] % 12000 - 6000) > 5990,
          f"{kind}: the audio keeps coming ({seen[-1][1]['sdr']['rate']} Hz in, {seen[-1][1]['sdr']['buffer_ms']} ms in store)")


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "./tailchaser-sdrreceiver"
    opuspkt = sys.argv[2] if len(sys.argv) > 2 else "./opuspkt"
    tmp = tempfile.mkdtemp(prefix="tailchaser-sdr-")
    print("a receiver on a web SDR")
    servers = {"openwebrx": Server(openwebrx), "kiwisdr": Server(kiwi), "web888": Server(kiwi), "ubersdr": Server(make_uber(opuspkt))}
    results = {}
    th = [threading.Thread(target=lambda k=k, s=s: results.__setitem__(k, run(exe, k, s, tmp))) for k, s in servers.items()]
    for t in th: t.start()
    for t in th: t.join()
    for kind, srv in servers.items():
        seen, log = results[kind]
        judge(kind, seen, log)
        said = srv.said
        if kind == "openwebrx":
            tune = [json.loads(m) for m in said if m.startswith("{") and '"offset_freq"' in m]
            check(any('"setsdr"' in m and '"uhf"' in m for m in said) and tune and tune[-1]["params"]["offset_freq"] == -800000
                  and tune[-1]["params"]["mod"] == "nfm" and tune[-1]["params"]["squelch_level"] == -150,
                  "openwebrx: it moves to the device that has the band and tunes there (offset -800 kHz, FM, squelch open)")
            check(not any("selectprofile" in m for m in said), "openwebrx: it never changes a profile")
            widths = [int(w) for w in __import__("re").findall(r"advice: the over's figures, for the repeater — .* width=(-?\d+)", log)]
            want = sorted(srv.widths)
            check(widths and want and all(min(want) - 1 <= w <= max(want) + 1 for w in widths) and max(want) > 8000,
                  f"openwebrx: the signal's width on the waterfall, for [advice]: {widths} Hz "
                  f"(the frames sent were {min(want or [0]):.0f}..{max(want or [0]):.0f} Hz wide, -20 dB)")
        elif kind in ("kiwisdr", "web888"):
            mod = [m for m in said if m.startswith("SET mod=")]
            check(mod and mod[0] == "SET mod=nbfm low_cut=-4000 high_cut=4000 freq=431200.000" and
                  any(m == "SET compression=0" for m in said) and any(m == "SET keepalive" for m in said),
                  f"{kind}: narrow FM on 431200 kHz, uncompressed, kept alive")
        else:
            post = [m for m in said if m.startswith("POST ")]
            ws = [h.split("\r\n")[0] for h in srv.heads if h.startswith("GET /ws?")]
            sid = json.loads(post[0][5:])["user_session_id"] if post else "-"
            check(post and ws and f"user_session_id={sid}" in ws[0] and "frequency=431200000" in ws[0]
                  and "mode=nfm" in ws[0] and "format=opus" in ws[0]
                  and all("user-agent:" in h.lower() for h in srv.heads),
                  "ubersdr: a session is asked for first, then narrow FM in Opus on 431200000 Hz with that session")
    if failed:
        print(f"{failed} check(s) FAILED   (files kept in {tmp})")
        return 1
    print("all checks passed")
    subprocess.run(["rm", "-rf", tmp])
    return 0


if __name__ == "__main__":
    sys.exit(main())
