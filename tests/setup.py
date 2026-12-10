#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""The first setup in the browser, Tailscale and the SSH keys.

    python3 tests/setup.py ./tailchaser-setup ./tailchaser-duplex tools/tailchaser-helper

tailchaser-setup and tailchaser-duplex run for real, and so does the root
helper — as this user, with every path under a temporary directory
(TAILCHASER_HELPER_TEST_ROOT) and stand-ins for systemctl, systemd-run,
tailscale and journalctl that write down what they were asked. No hardware,
no root, no network.
"""
import base64
import hashlib
import http.client
import json
import os
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from admin import Client, wait_up        # noqa: E402  (the portal's client of the admin suite)
import admin as admin_suite              # noqa: E402

failed = 0
GOOD_KEY = "tskey-auth-kGOODGOODGOOD-0123456789abcdefghij"
BAD_KEY = "tskey-auth-kWRONGWRONG-9876543210zyxwvutsrq"
LINK_KEY = "a-secret-link-key-77"


def check(ok, what):
    global failed
    print(f"  {'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        failed += 1


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def sshstr(b):
    return len(b).to_bytes(4, "big") + b


def pubkey(kind="ssh-ed25519", comment="joeri@shack", bits=0):
    if kind == "ssh-ed25519":
        blob = sshstr(b"ssh-ed25519") + sshstr(os.urandom(32))
    else:
        n = (1 << (bits - 1)) | int.from_bytes(os.urandom(bits // 8), "big") | 1
        blob = sshstr(b"ssh-rsa") + sshstr(b"\x01\x00\x01") + sshstr(b"\x00" + n.to_bytes(bits // 8, "big"))
    fp = "SHA256:" + base64.b64encode(hashlib.sha256(blob).digest()).decode().rstrip("=")
    return f"{kind} {base64.b64encode(blob).decode()} {comment}".strip(), fp


SYSTEMCTL = r'''#!/bin/sh
R="$(dirname "$0")/.."
echo "systemctl $*" >> "$R/log"
case "$*" in
    "enable --now tailscaled.service") [ "$(cat "$R/ts_state")" != down ] || echo NeedsLogin > "$R/ts_state" ;;
    "disable --now tailscaled.service") echo down > "$R/ts_state" ;;
    "is-active --quiet ssh.service") [ -f "$R/ssh_on" ]; exit $? ;;
    "enable --now ssh.service") : > "$R/ssh_on" ;;
    show*NRestarts*) cat "$R/unit_restarts" 2>/dev/null || echo 0 ;;
    show*soundcard*) cat "$R/sound_state" 2>/dev/null || echo inactive ;;
    show*) cat "$R/unit_state" ;;
esac
exit 0
'''
TAILSCALE = r'''#!/bin/sh
R="$(dirname "$0")/.."
echo "tailscale $*" >> "$R/log"
S="$(cat "$R/ts_state")"
case "$1" in
    version) echo 1.99.0 ;;
    status)
        [ "$S" != down ] || { echo "failed to connect to local tailscaled" >&2; exit 1; }
        if [ "$S" = Login ]; then
            echo '{"BackendState":"NeedsLogin","AuthURL":"https://login.tailscale.com/a/1a2b3c4d5e6f","TailscaleIPs":null,"Self":{"HostName":"tailchaser","DNSName":""}}'
        elif [ "$S" = Running ]; then
            echo '{"BackendState":"Running","TailscaleIPs":["100.101.102.103","fd7a:115c::1"],"Self":{"HostName":"'"$(cat "$R/ts_host")"'","DNSName":"on0tst.tail1234.ts.net."},"CurrentTailnet":{"Name":"example.org"}}'
        else
            echo '{"BackendState":"NeedsLogin","TailscaleIPs":null,"Self":{"HostName":"tailchaser","DNSName":""}}'
        fi ;;
    up)
        KEY=""; HOST=tailchaser; SSH=false; BYKEY=""
        for a in "$@"; do
            case "$a" in
                --ssh) SSH=true ;;
                --auth-key=file:*) BYKEY=1 ;;
            esac
            case "$a" in
                --auth-key=file:*) F="${a#--auth-key=file:}"; KEY="$(cat "$F")"; stat -c %a "$F" > "$R/keyfile_mode" ;;
                --auth-key=*) echo "KEY-IN-ARGV" >> "$R/log" ;;
                --hostname=*) HOST="${a#--hostname=}" ;;
            esac
        done
        echo "{\"RunSSH\":$SSH}" > "$R/ts_prefs"
        if [ -z "$BYKEY" ]; then
            # a login in a browser: the link is there, and somebody has to open it
            [ ! -f "$R/ts_offline" ] || exit 1
            echo "$HOST" > "$R/ts_host"; echo Login > "$R/ts_state"
            [ ! -f "$R/ts_nobody" ] || { echo NeedsLogin > "$R/ts_state"; echo "timeout waiting for login" >&2; exit 1; }
        elif [ "$KEY" = "$(cat "$R/good_key")" ]; then echo Running > "$R/ts_state"; echo "$HOST" > "$R/ts_host"
        else echo "backend error: invalid key: $KEY not valid" >&2; exit 1; fi ;;
    debug) cat "$R/ts_prefs" 2>/dev/null ;;
    logout) [ "$S" = down ] || echo NeedsLogin > "$R/ts_state" ;;
esac
exit 0
'''
LOGGED = '#!/bin/sh\necho "systemd-run $*" >> "$(dirname "$0")/../log"\n'
# ...and the one unit that has to run for real: the wait for a Tailscale login
SYSTEMD_RUN = LOGGED + '''case "$*" in *tailscale-wait*) while [ "$1" != -- ]; do shift; done; shift; "$@" >/dev/null 2>&1 & ;; esac
'''
JOURNALCTL = '#!/bin/sh\necho "audio: cannot open plughw:0: No such device"\n'


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "./tailchaser-setup"
    duplex = sys.argv[2] if len(sys.argv) > 2 else "./tailchaser-duplex"
    helper = os.path.abspath(sys.argv[3] if len(sys.argv) > 3 else "tools/tailchaser-helper")
    bins = os.path.dirname(os.path.abspath(duplex))
    tmp = tempfile.mkdtemp(prefix="tailchaser-setup-")
    root, state = f"{tmp}/root", f"{tmp}/state"
    etc = f"{root}/etc/tailchaser"
    for d in (f"{root}/bin", etc, f"{root}/usr/local/sbin", f"{root}/home/sysop", f"{root}/boot/firmware", state):
        os.makedirs(d)
    for name, text in (("systemctl", SYSTEMCTL), ("tailscale", TAILSCALE), ("systemd-run", SYSTEMD_RUN),
                       ("journalctl", JOURNALCTL), ("ssh-keygen", LOGGED.replace("systemd-run", "ssh-keygen"))):
        with open(f"{root}/bin/{name}", "w") as f:
            f.write(text)
        os.chmod(f"{root}/bin/{name}", 0o755)
    for r in ("simplex", "duplex", "receiver", "transmitter", "sdrreceiver"):
        shutil.copy(f"config/{r}.conf.example", etc)
        os.symlink(f"{bins}/tailchaser-{r}", f"{root}/usr/local/sbin/tailchaser-{r}")
    os.symlink(os.path.abspath(exe), f"{root}/usr/local/sbin/tailchaser-setup")
    firmware = "# the Pi's own\ndtparam=audio=off\n[all]\nenable_uart=1\n"
    for name, text in (("ts_state", "down\n"), ("good_key", GOOD_KEY + "\n"), ("unit_state", "active\n"), ("log", ""),
                       ("etc/tailchaser/system.conf", "SSH_USER=sysop\n"), ("boot/firmware/config.txt", firmware)):
        with open(f"{root}/{name}", "w") as f:
            f.write(text)
    env = dict(os.environ, TAILCHASER_HELPER=helper, TAILCHASER_HELPER_TEST_ROOT=root)
    log = f"{tmp}/setup.log"
    calls = lambda: open(f"{root}/log").read()          # noqa: E731

    def run_helper(*args, data=b"", **more):
        r = subprocess.run([helper, *args], input=data, capture_output=True, env=dict(env, **more), timeout=60)
        return r.returncode, r.stdout.decode() + r.stderr.decode()

    port = free_port()
    base = f"http://127.0.0.1:{port}"
    print("the first setup, Tailscale and the SSH keys")
    args = [exe, "-p", str(port), "-b", "127.0.0.1", "-s", f"{state}/admin-setup.conf", "-d", etc,
            "-x", f"{root}/usr/local/sbin"]
    proc = subprocess.Popen(args, stderr=open(log, "a"), env=env)
    node = None
    try:
        check(wait_up(base), "tailchaser-setup is up, without a configuration, a radio or a sound card")
        h = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        h.request("GET", "/")
        r = h.getresponse()
        check(r.status == 302 and r.getheader("Location") == "/admin", "its front page is the admin portal")
        c = Client(base)
        code, r = c.call("/admin/api/session")
        check(r["role"] == "setup" and r["setup"] is True and r["system"] is False and r["must_change"] is True,
              "the portal says the box is not set up; a stranger is told nothing more")
        code, r = c.call("/admin/api/setup")
        check(code == 401, "the setup is not open without a login")
        code, r = c.call("/admin/api/login", {"user": "admin", "pass": "admin"})
        check(code == 200 and r["must_change"] is True, "admin / admin logs in")
        code, r = c.call("/admin/api/setup")
        code2, r2 = c.call("/admin/api/tailscale/up", {"authkey": GOOD_KEY})
        code3, r3 = c.call("/admin/api/setup", {"role": "duplex"})
        check(code == 403 and code2 == 403 and code3 == 403 and calls() == "",
              "with the first password neither the setup nor Tailscale is open")
        code, r = c.call("/admin/api/password", {"old": "admin", "new": "a-better-password"})
        code, r = c.call("/admin/api/session")
        check(r["must_change"] is False and r["system"] is True, "after the password change the portal is open")
        code, r = c.call("/admin/api/config")
        check(code == 404, "there is no configuration to edit yet")

        # ---- what the setup asks ----
        code, r = c.call("/admin/api/setup")
        roles = {x["role"]: x for x in r["roles"]}
        check(sorted(roles) == ["duplex", "receiver", "sdrreceiver", "simplex", "transmitter"]
              and roles["duplex"]["sound"] and not roles["sdrreceiver"]["sound"] and r["failed"] == ""
              and [a[0] for a in r["audio"]] == ["wm8960", "tlv320", "none"],
              "the setup offers the five programs and the three sound cards")
        names = lambda role: [f["name"] for f in roles[role]["fields"] if f["required"]]      # noqa: E731
        check(names("duplex") == ["reflector.callsign", "reflector.default_tg", "radio.freq_rx", "radio.freq_tx",
                                  "ident.callsign"]
              and names("receiver") == ["radio.freq_rx"] and "receiver.host" in names("transmitter")
              and names("sdrreceiver") == ["sdr.url", "sdr.freq", "uplink.auth_key"] and "radio.freq" in names("simplex"),
              "...and for each program the settings that have no default")
        form = {"role": "duplex", "audio": "wm8960", "board": "rptr", "reflector.host": "127.0.0.1:5300",
                "reflector.callsign": "ON0TST", "reflector.default_tg": "8", "reflector.auth_key": LINK_KEY,
                "radio.freq_rx": "431.2000", "radio.freq_tx": "438.8000", "ident.callsign": "ON0TST",
                "radio.type": "none"}
        code, r = c.call("/admin/api/setup", dict(form, **{"radio.freq_tx": ""}))
        check(r["ok"] is False and "Output frequency" in r["error"], "a setting that is needed and left empty is asked for")
        code, r = c.call("/admin/api/setup", dict(form, **{"radio.type": "sa828"}))
        check(r["ok"] is False and "Radio" in r["error"], "a choice that is not one of the choices is refused")
        code, r = c.call("/admin/api/setup", dict(form, **{"ident.callsign": "ON0TST\nptt_line = 4"}))
        check(r["ok"] is False, "a value cannot bring a second line into the configuration")
        code, r = c.call("/admin/api/setup", dict(form, audio="hdmi"))
        check(r["ok"] is False, "a sound card that is not one of the three is refused")
        code, r = c.call("/admin/api/setup", dict(form, **{"radio.type": "sa818", "radio.freq_tx": "145.6000"}))
        check(r["ok"] is False and "same band" in r.get("said", "") and not os.path.exists(f"{etc}/duplex.conf")
              and "setup-apply" not in calls() and "systemctl" not in calls(),
              "a configuration tailchaser-duplex refuses is not written, it says why, and nothing is switched")
        code, text = c.call("/admin/api/setup/preview", dict(form, **{"radio.freq_tx": ""}))
        check(code == 200 and isinstance(text, str) and "\ncallsign      = ON0TST\n" in text
              and "\nfreq_rx       = 431.2000\n" in text and "#freq_tx" in text and "[announce]" in text,
              "the whole configuration can be looked at first: the example with the answers filled in")

        # ---- Tailscale ----
        code, r = c.call("/admin/api/system")
        check(r["ok"] and r["tailscale"] == {"installed": True, "state": "off", "hostname": "", "name": "", "ip": "",
                                             "tailnet": "", "login_url": "", "ssh": False},
              "Tailscale is installed and off")

        # with a login link
        ts = lambda text: open(f"{root}/ts_state", "w").write(text + "\n")       # noqa: E731
        open(f"{root}/ts_offline", "w").close()
        t0 = time.time()
        code, r = c.call("/admin/api/tailscale/login", {})
        check(r["ok"] is False and "no login link" in r["error"] and "disable --now tailscaled.service" in calls(),
              "no link from Tailscale (no internet): the page says so, and Tailscale is off again")
        os.remove(f"{root}/ts_offline")
        code, r = c.call("/admin/api/tailscale/login", {"hostname": "not a name"})
        check(r["ok"] is False and "name" in r["error"], "a name that is not a host name is refused")
        t0 = time.time()
        code, r = c.call("/admin/api/tailscale/login", {"hostname": "ON0TST", "ssh": 1})
        took = time.time() - t0
        check(r["ok"] and r["tailscale"]["login_url"] == "https://login.tailscale.com/a/1a2b3c4d5e6f"
              and r["tailscale"]["state"] == "waiting for your login" and r["tailscale"]["ip"] == "" and took < 5,
              f"joining with a login link: the link is on the page at once ({took:.1f} s)")
        check("--unit=tailchaser-tailscale-login.service" in calls() and "tailscale up --reset --ssh --hostname=on0tst --timeout=15m" in calls(),
              "...and the waiting for the login is a unit of its own, not the page's")
        code, r = c.call("/admin/api/system")
        check(r["tailscale"]["login_url"] != "" and r["tailscale"]["state"] != "connected", "while nobody has logged in the card keeps the link")
        ts("Running")                                   # somebody opened the link and logged in
        code, r = c.call("/admin/api/system")
        check(r["tailscale"]["state"] == "connected" and r["tailscale"]["login_url"] == "" and r["tailscale"]["ssh"] is True
              and r["tailscale"]["ip"] == "100.101.102.103" and r["tailscale"]["hostname"] == "on0tst",
              "after the login: connected, with name and address, Tailscale SSH on as asked, and no link any more")
        code, r = c.call("/admin/api/tailscale/down", {})
        check(r["ok"] and r["tailscale"]["state"] == "off" and "systemctl stop tailchaser-tailscale-login.service" in calls(),
              "leaving (or Cancel while it waits) stops the wait and switches Tailscale off")
        open(f"{root}/ts_nobody", "w").close()
        before = calls()
        code, r = c.call("/admin/api/tailscale/login", {})
        time.sleep(1.0)
        os.remove(f"{root}/ts_nobody")
        check(r["ok"] is False and open(f"{root}/ts_state").read().strip() == "down"
              and "--ssh" not in calls()[len(before):],
              "nobody logs in before the link runs out: Tailscale is off again; Tailscale SSH is off unless asked for")

        # with an auth key
        before = calls()
        code, r = c.call("/admin/api/tailscale/up", {"authkey": "hello"})
        check(r["ok"] is False and "auth key" in r["error"] and "tailscale up" not in calls()[len(before):],
              "something that is not an auth key never reaches Tailscale")
        code, r = c.call("/admin/api/tailscale/up", {"authkey": BAD_KEY, "hostname": "on0tst"})
        check(r["ok"] is False and "did not join" in r["error"] and BAD_KEY not in json.dumps(r)
              and "disable --now tailscaled.service" in calls(),
              "a key Tailscale refuses: the page says so without repeating the key, and Tailscale is off again")
        code, r = c.call("/admin/api/tailscale/up", {"authkey": GOOD_KEY, "hostname": "bad name!"})
        check(r["ok"] is False and "name" in r["error"], "a name that is not a host name is refused")
        code, r = c.call("/admin/api/tailscale/up", {"authkey": " " + GOOD_KEY + "\n", "hostname": "ON0TST"})
        check(r["ok"] and r["tailscale"]["state"] == "connected" and r["tailscale"]["ip"] == "100.101.102.103"
              and r["tailscale"]["name"] == "on0tst.tail1234.ts.net" and r["tailscale"]["hostname"] == "on0tst"
              and r["tailscale"]["tailnet"] == "example.org" and "enable --now tailscaled.service" in calls()
              and r["tailscale"]["ssh"] is False,
              "a good key joins the tailnet: state, name and address are shown")
        everything = calls() + open(log).read() + json.dumps(r)
        check(GOOD_KEY not in everything and BAD_KEY not in everything and "KEY-IN-ARGV" not in everything
              and open(f"{root}/keyfile_mode").read().strip() == "600"
              and not os.path.exists(f"{root}/run/tailchaser-helper/authkey"),
              "the key is in no log, no answer and no command line; its file was root's alone and is gone")
        code, r = c.call("/admin/api/tailscale/down", {})
        check(r["ok"] and r["tailscale"]["state"] == "off" and "tailscale logout" in calls(),
              "leaving the tailnet logs out and switches Tailscale off")

        # ---- SSH keys ----
        key, fp = pubkey()
        code, r = c.call("/admin/api/system")
        check(r["ssh"] == {"user": "sysop", "keys": [], "max": 32, "running": False}, "no SSH keys yet, the SSH server is off")
        code, r = c.call("/admin/api/ssh/add", {"key": key})
        ak = f"{root}/home/sysop/.ssh/authorized_keys"
        check(r["ok"] and r["ssh"]["keys"] == [{"type": "ssh-ed25519", "bits": 256, "fingerprint": fp, "comment": "joeri@shack"}]
              and open(ak).read() == key + "\n" and stat.S_IMODE(os.stat(ak).st_mode) == 0o600
              and stat.S_IMODE(os.stat(os.path.dirname(ak)).st_mode) == 0o700,
              "a public key is added for the login user, and listed with its fingerprint")
        check(r["ssh"]["running"] is True and "enable --now ssh.service" in calls(), "...and the SSH server is switched on with it")
        code, r = c.call("/admin/api/ssh/add", {"key": key.replace("joeri@shack", "again")})
        check(r["ok"] is False and "already" in r["error"], "the same key twice is refused")
        weak, _ = pubkey("ssh-rsa", "old@laptop", 2048)
        strong, fp_rsa = pubkey("ssh-rsa", "rsa@laptop", 4096)
        bad = {
            "a private key": "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXk=\n-----END OPENSSH PRIVATE KEY-----",
            "an RSA key of 2048 bits": weak,
            "a key with a command in front": 'command="/bin/sh" ' + pubkey()[0],
            "two keys at once": pubkey()[0] + "\n" + pubkey()[0],
            "a key that was cut short": key[:40],
            "a key of another type than it says": "ssh-rsa " + key.split()[1],
        }
        for what, text in bad.items():
            code, r = c.call("/admin/api/ssh/add", {"key": text})
            check(r["ok"] is False and r["error"], what + " is refused")
        code, r = c.call("/admin/api/ssh/add", {"key": strong})
        check(r["ok"] and [k["bits"] for k in r["ssh"]["keys"]] == [256, 4096] and len(open(ak).read().splitlines()) == 2,
              "an RSA key of 4096 bits is taken")
        code, r = c.call("/admin/api/ssh/remove", {"fingerprint": "SHA256:" + "A" * 43})
        check(r["ok"] is False, "removing a key that is not there says so")
        code, r = c.call("/admin/api/ssh/remove", {"fingerprint": fp + "; rm -rf /"})
        check(r["ok"] is False and len(open(ak).read().splitlines()) == 2, "a fingerprint that is not one is refused")
        code, r = c.call("/admin/api/ssh/remove", {"fingerprint": fp})
        check(r["ok"] and [k["fingerprint"] for k in r["ssh"]["keys"]] == [fp_rsa] and open(ak).read() == strong + "\n",
              "a key is removed by its fingerprint; the other one stays")
        check("disable --now ssh.service" not in calls() and "disable ssh" not in calls(),
              "the SSH server is never switched off from the page")

        # ---- the setup itself ----
        before = calls()
        code, r = c.call("/admin/api/setup", form)
        check(r == {"ok": True, "role": "duplex", "reboot": True},
              "the setup is taken; with a new sound card in config.txt the box restarts")
        conf = open(f"{etc}/duplex.conf").read()
        check("\ncallsign      = ON0TST\n" in conf and "\nfreq_tx       = 438.8000\n" in conf and "\ntype          = none\n" in conf
              and f"\nauth_key      = {LINK_KEY}\n" in conf and "\nhost          = 127.0.0.1:5300\n" in conf
              and subprocess.run([duplex, "-t", "-c", f"{etc}/duplex.conf"], capture_output=True).returncode == 0
              and stat.S_IMODE(os.stat(f"{etc}/duplex.conf").st_mode) == 0o660,
              "/etc/tailchaser/duplex.conf is the example with the answers in it, and tailchaser-duplex takes it")
        check(open(f"{etc}/soundcard.conf").read() == "AUDIO=wm8960\nBOARD=rptr\n",
              "the sound card and the repeater board are in soundcard.conf, for tailchaser-soundcard")
        fw = open(f"{root}/boot/firmware/config.txt").read()
        check(fw.startswith(firmware) and "dtoverlay=wm8960-soundcard\n" in fw and "dtparam=i2s=on\n" in fw
              and fw.count("TailChaser sound card") == 2,
              "config.txt loads the WM8960 at boot, in a block of its own; what was there stays")
        new = calls()[len(before):]
        check("systemctl enable tailchaser-duplex.service" in new and "systemctl disable tailchaser-setup.service" in new
              and "systemctl enable tailchaser-soundcard.service" in new and "systemctl disable tailchaser-simplex.service" in new
              and "enable tailchaser-simplex" not in new and "enable tailchaser-receiver" not in new,
              "tailchaser-duplex is enabled, the setup pages and the other four are not")
        check("systemd-run --on-active=1 systemctl reboot" in new and open(f"{etc}/.setup-pending").read() == "duplex\n",
              "the box reboots a second later, and the setup waits to see the program come up")
        check(LINK_KEY not in open(log).read() and LINK_KEY not in calls() and not os.path.exists(f"{state}/admin-setup.conf.candidate.conf"),
              "the reflector password is in no log and in no file left behind")
        passline = [s for s in open(f"{state}/admin-setup.conf").read().splitlines() if s.startswith("pass=")]
        check(passline and passline[0] in open(f"{state}/admin-duplex.conf").read().splitlines(),
              "the admin password goes along to tailchaser-duplex")

        # ---- the check afterwards ----
        rc, out = run_helper("setup-check", TAILCHASER_CHECK_WAIT="3", TAILCHASER_CHECK_GOOD="1")
        check(rc == 0 and not os.path.exists(f"{etc}/.setup-pending") and "enable tailchaser-setup.service" not in calls(),
              "the program stays up: the setup is over")
        with open(f"{etc}/.setup-pending", "w") as f:
            f.write("duplex\n")
        with open(f"{root}/unit_state", "w") as f:
            f.write("activating\n")
        before = calls()
        rc, out = run_helper("setup-check", TAILCHASER_CHECK_WAIT="2", TAILCHASER_CHECK_GOOD="1")
        new = calls()[len(before):]
        check(rc == 0 and "systemctl disable --now tailchaser-duplex.service" in new
              and "systemctl enable tailchaser-setup.service" in new and "systemctl start --no-block tailchaser-setup.service" in new
              and not os.path.exists(f"{etc}/.setup-pending"),
              "the program does not come up (no sound card): it is stopped and the setup pages are back")
        code, r = c.call("/admin/api/setup")
        check("did not start" in r["failed"] and "cannot open plughw:0" in r["failed"] and roles and
              {x["role"]: x["has_conf"] for x in r["roles"]}["duplex"] is True,
              "...and they say why, with what the program said")

        # ...and soon, when it is plain that it will not work
        for name, text, what in (("unit_restarts", "3\n", "started again three times"),
                                 ("unit_state", "failed\n", "given up for good (a configuration it refuses)"),
                                 ("sound_state", "failed\n", "the sound card is not there")):
            with open(f"{etc}/.setup-pending", "w") as f:
                f.write("duplex\n")
            with open(f"{root}/{name}", "w") as f:
                f.write(text)
            before, t0 = calls(), time.time()
            rc, out = run_helper("setup-check", TAILCHASER_CHECK_WAIT="30", TAILCHASER_CHECK_GOOD="1")
            took = time.time() - t0
            check(rc == 0 and took < 5 and "systemctl enable tailchaser-setup.service" in calls()[len(before):]
                  and not os.path.exists(f"{etc}/.setup-pending"),
                  f"{what}: the setup pages are back at once ({took:.1f} s), not after the whole wait")
            if name == "unit_state":
                with open(f"{root}/unit_state", "w") as f:
                    f.write("activating\n")
            else:
                os.remove(f"{root}/{name}")

        # ---- once more, from the configuration that is there ----
        before = calls()
        code, text = c.call("/admin/api/setup/preview", {"role": "duplex", "audio": "none", "board": "none", "keep": 1,
                                                         "radio.freq_tx": "438.9000"})
        check(isinstance(text, str) and "\nfreq_tx       = 438.9000\n" in text and "\ncallsign      = ON0TST\n" in text,
              "a second setup can start from the configuration on the box")
        code, r = c.call("/admin/api/setup", {"role": "duplex", "audio": "none", "board": "none",
                                              "conf": text.replace("hang_ms       = ", "hang_ms = 1234 #")})
        new = calls()[len(before):]
        fw = open(f"{root}/boot/firmware/config.txt").read()
        check(r["ok"] and r["reboot"] is True and fw == firmware and not os.path.exists(f"{etc}/soundcard.conf")
              and "systemctl disable tailchaser-soundcard.service" in new,
              "without the audio HAT: config.txt is as it was, soundcard.conf is gone")
        check("hang_ms = 1234" in open(f"{etc}/duplex.conf").read() and "438.8000" in open(f"{etc}/duplex.conf.before-setup").read(),
              "the configuration as edited on the page is written; the one before is kept")
        # the TI TLV320 module: TailChaser's own overlay, and the firmware lets go of the codec's reset
        conf_now = open(f"{etc}/duplex.conf").read()
        tlv = {"role": "duplex", "audio": "tlv320", "board": "none", "conf": conf_now}
        os.makedirs(f"{root}/boot/firmware/overlays")
        open(f"{root}/boot/firmware/overlays/tailchaser-audiosense.dtbo", "w").close()
        code, r = c.call("/admin/api/setup", tlv)
        fw = open(f"{root}/boot/firmware/config.txt").read()
        check(r["ok"] and r["reboot"] is True and "dtparam=i2s=on\ngpio=26=op,dh\ndtoverlay=tailchaser-audiosense\n" in fw
              and "dtoverlay=audiosense-pi" not in fw and open(f"{etc}/soundcard.conf").read() == "AUDIO=tlv320\n",
              "the TLV320 module: TailChaser's overlay, with the codec's reset (GPIO 26) released by the firmware")
        os.remove(f"{root}/boot/firmware/overlays/tailchaser-audiosense.dtbo")
        code, r = c.call("/admin/api/setup", tlv)
        fw = open(f"{root}/boot/firmware/config.txt").read()
        check(r["ok"] and "dtoverlay=audiosense-pi\n" in fw and "gpio=26" not in fw and "tailchaser-audiosense" not in fw,
              "...where that overlay is not installed: the kernel's audiosense-pi")
        with open(f"{root}/boot/firmware/config.txt", "w") as f:
            f.write(firmware + "dtoverlay=audiosense-pi\n")
        open(f"{root}/boot/firmware/overlays/tailchaser-audiosense.dtbo", "w").close()
        code, r = c.call("/admin/api/setup", tlv)
        check(r["ok"] and open(f"{root}/boot/firmware/config.txt").read() == firmware + "dtoverlay=audiosense-pi\n",
              "a box that loads the card with a line of its own keeps that line")
        with open(f"{root}/boot/firmware/config.txt", "w") as f:
            f.write(firmware)
        before = calls()
        code, r = c.call("/admin/api/setup", {"role": "sdrreceiver", "sdr.type": "kiwisdr", "sdr.url": "http://127.0.0.1:8073",
                                              "sdr.freq": "431.2000", "uplink.auth_key": LINK_KEY})
        new = calls()[len(before):]
        sdr = open(f"{etc}/sdrreceiver.conf").read() if os.path.exists(f"{etc}/sdrreceiver.conf") else ""
        check(r.get("ok") and r["reboot"] is False and "\nhttp_port     = 8080\n" in sdr and "\ntype          = kiwisdr\n" in sdr
              and "systemctl enable tailchaser-sdrreceiver.service" in new and "systemctl disable tailchaser-duplex.service" in new
              and "systemd-run --on-active=1 systemctl start --no-block tailchaser-sdrreceiver.service tailchaser-setup-check.service" in new,
              "an SDR receiver: no sound card, no reboot — it is started at once, on port 8080")

        # ---- the helper says no ----
        for what, a in (("a program that does not exist", ("setup-apply", "repeater", "none", "none")),
                        ("a sound card that does not exist", ("setup-apply", "duplex", "usb; reboot", "none")),
                        ("a command that does not exist", ("shell",)),
                        ("too many arguments", ("reboot", "now"))):
            before = calls()
            rc, out = run_helper(*a, data=conf.encode())
            check(rc != 0 and calls() == before, "the helper refuses " + what)
        before = calls()
        rc, out = run_helper("setup-apply", "transmitter", "none", "none", data=conf.encode())
        check(rc == 1 and "refuses this configuration" in out and "[receiver] host" in out
              and not os.path.exists(f"{etc}/transmitter.conf") and calls() == before,
              "the helper checks the configuration with the program itself, whatever the page said")
        r = subprocess.run([helper, "status"], capture_output=True, env={"PATH": os.environ["PATH"]})
        check(r.returncode == 1 and b"root" in r.stderr, "the helper is of no use to somebody who is not root")
        proc.terminate()
        check(proc.wait(timeout=5) == 0, "tailchaser-setup stops cleanly")

        # ---- the program that was set up: the same pages, and the way back ----
        nport = free_port()
        nbase = f"http://127.0.0.1:{nport}"
        nconf = f"{tmp}/duplex.conf"
        with open(nconf, "w") as f:
            f.write(conf.replace("alsa_device   = plughw:0", "alsa_device   = file:pause:120000")
                    .replace("http_port     = 8080", f"http_port     = {nport}")
                    .replace("#admin_file   = /var/lib/tailchaser/admin-<role>.conf", f"admin_file = {state}/admin-duplex.conf")
                    .replace("pki_dir       = /var/lib/tailchaser/pki", f"pki_dir = {tmp}/pki")
                    .replace("bind          = 0.0.0.0", "bind = 127.0.0.1"))
        nlog = f"{tmp}/node.log"
        node = subprocess.Popen([duplex, "-c", nconf], stderr=open(nlog, "a"))
        check(wait_up(nbase), "tailchaser-duplex runs on the configuration the setup wrote (with a file for a sound card)")
        d = Client(nbase)
        code, r = d.call("/admin/api/login", {"user": "admin", "pass": "a-better-password"})
        check(code == 200 and r["must_change"] is False, "the password chosen in the setup logs in there")
        code, r = d.call("/admin/api/session")
        code2, r2 = d.call("/admin/api/system")
        check(r["setup"] is False and r["system"] is False and code2 == 404,
              "a node without the helper (set up by hand with bootstrap.sh) has no Tailscale and SSH cards")
        node.terminate()
        node.wait(timeout=10)
        node = subprocess.Popen([duplex, "-c", nconf], stderr=open(nlog, "a"), env=env)
        check(wait_up(nbase), "...and with the helper")
        d = Client(nbase)
        d.call("/admin/api/login", {"user": "admin", "pass": "a-better-password"})
        code, r = d.call("/admin/api/session")
        code2, r2 = d.call("/admin/api/system")
        check(r["setup"] is False and r["system"] is True and r["role"] == "duplex" and r2["ok"]
              and r2["ssh"]["keys"][0]["fingerprint"] == fp_rsa and r2["tailscale"]["state"] == "off",
              "the same Tailscale and SSH cards are in the admin portal of the program")
        code, r = d.call("/admin/api/setup")
        code2, r2 = d.call("/admin/api/setup", form)
        check(code == 404 and code2 == 404, "the setup itself is not there: this box is set up")
        before = calls()
        code, r = d.call("/admin/api/setup/again", {"pass": "admin"})
        check(r["ok"] is False and calls() == before, "setting up again wants the admin password, and the right one")
        os.remove(f"{state}/admin-setup.conf")
        code, r = d.call("/admin/api/setup/again", {"pass": "a-better-password"})
        new = calls()[len(before):]
        check(r["ok"] and "systemctl enable tailchaser-setup.service" in new and "systemctl disable tailchaser-duplex.service" in new
              and "systemd-run --on-active=1 systemctl start --no-block tailchaser-setup.service" in new
              and passline[0] in open(f"{state}/admin-setup.conf").read(),
              "with it: the program is disabled, the setup pages come back, with the same password")
        before = calls()
        code, r = d.call("/admin/api/reboot", {})
        check(r["ok"] and calls()[len(before):] == "systemd-run --on-active=1 systemctl reboot\n", "a reboot is asked for from the page")
    finally:
        for p in (proc, node):
            if p and p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    p.kill()
    total = failed + admin_suite.failed
    if total:
        print(f"{total} check(s) FAILED   (files kept in {tmp})")
        return 1
    print("all checks passed")
    shutil.rmtree(tmp)
    return 0


if __name__ == "__main__":
    sys.exit(main())
