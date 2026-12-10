#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
"""Runs INSIDE the container that tests/system.sh starts, as root."""
import json
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, "/src/tests")
from admin import Client, wait_up            # noqa: E402
from setup import GOOD_KEY, TAILSCALE, pubkey  # noqa: E402

BASE = "http://127.0.0.1:8080"
ETC = "/etc/tailchaser"
failed = 0


def check(ok, what):
    global failed
    print(f"  {'ok  ' if ok else 'FAIL'} {what}", flush=True)
    if not ok:
        failed += 1


def sh(cmd, **kw):
    return subprocess.run(cmd, shell=True, capture_output=True, text=True, **kw)


def state(unit, what="is-active"):
    return sh(f"systemctl {what} {unit}").stdout.strip()


def wait_for(seconds, cond):
    end = time.time() + seconds
    while time.time() < end:
        try:
            if cond():
                return True
        except (OSError, ValueError, KeyError):
            pass
        time.sleep(0.5)
    return False


def role():
    c = Client(BASE)
    return c.call("/admin/api/session")[1]["role"]


def main():
    print("the box: build, install, as image/customize.sh does")
    shutil.copytree("/src", "/opt/tailchaser", ignore=shutil.ignore_patterns(".git", "work", "out"))
    sh("make -C /opt/tailchaser clean")              # what was built on the machine outside is not for this one
    sh("useradd --system --no-create-home --shell /usr/sbin/nologin tailchaser; groupadd --system gpio; "
       "usermod -aG audio,gpio,dialout tailchaser; useradd --create-home --shell /bin/bash sysop; passwd -l sysop")
    r = sh("make -C /opt/tailchaser -j8 && make -C /opt/tailchaser install && "
           "make -C /opt/tailchaser install-system SSH_USER=sysop && "
           "install -d -m 700 -o tailchaser -g tailchaser /var/lib/tailchaser")
    check(r.returncode == 0, "TailChaser is built and installed, with the helper and its sudo rule")
    if r.returncode != 0:
        print(r.stdout[-2000:], r.stderr[-2000:])
        return 1
    # a stand-in for Tailscale: the command of tests/setup.py, and a daemon that only sleeps
    os.makedirs("/opt/ts/bin")
    with open("/opt/ts/bin/tailscale", "w") as f:
        f.write(TAILSCALE)
    os.chmod("/opt/ts/bin/tailscale", 0o755)
    with open("/usr/bin/tailscale", "w") as f:
        f.write('#!/bin/sh\nexec /opt/ts/bin/tailscale "$@"\n')
    os.chmod("/usr/bin/tailscale", 0o755)
    for name, text in (("ts_state", "NeedsLogin\n"), ("ts_host", "tailchaser\n"), ("good_key", GOOD_KEY + "\n"), ("log", "")):
        with open("/opt/ts/" + name, "w") as f:
            f.write(text)
    with open("/etc/systemd/system/tailscaled.service", "w") as f:
        f.write("[Service]\nExecStart=/bin/sleep infinity\n[Install]\nWantedBy=multi-user.target\n")
    sh("systemctl daemon-reload")
    sh("systemctl enable --now tailchaser-setup.service tailchaser-setup-check.service")
    check(wait_up(BASE) and role() == "setup" and state("tailchaser-setup") == "active",
          "the setup pages are up: no configuration, none of the five programs enabled")
    check(sh("sudo -n -u tailchaser sudo -n /bin/true").returncode != 0
          and sh("sudo -n -u tailchaser sudo -n /usr/local/lib/tailchaser/tailchaser-helper status").returncode == 0,
          "the user tailchaser may run the helper as root, and nothing else")

    c = Client(BASE)
    c.call("/admin/api/login", {"user": "admin", "pass": "admin"})
    c.call("/admin/api/password", {"old": "admin", "new": "a-better-password"})
    code, r = c.call("/admin/api/system")
    check(code == 200 and r.get("ok") and r["ssh"]["user"] == "sysop" and r["ssh"]["running"] is False
          and r["tailscale"]["state"] in ("off", "not joined"),
          "from the pages, through sudo: the state of Tailscale and SSH")
    key, fp = pubkey()
    code, r = c.call("/admin/api/ssh/add", {"key": key})
    st = os.stat("/home/sysop/.ssh/authorized_keys") if os.path.exists("/home/sysop/.ssh/authorized_keys") else None
    check(r.get("ok") and st and st.st_mode & 0o777 == 0o600 and st.st_uid == os.stat("/home/sysop").st_uid
          and open("/home/sysop/.ssh/authorized_keys").read() == key + "\n",
          "an SSH key is added: sysop's own file, for sysop alone")
    check(wait_for(10, lambda: state("ssh") == "active") and state("ssh", "is-enabled") == "enabled",
          "...and the SSH server is switched on")
    code, r = c.call("/admin/api/tailscale/up", {"authkey": GOOD_KEY, "hostname": "on0tst"})
    check(r.get("ok") and r["tailscale"]["state"] == "connected" and state("tailscaled", "is-enabled") == "enabled"
          and GOOD_KEY not in sh("journalctl --no-pager").stdout and GOOD_KEY not in open("/opt/ts/log").read(),
          "a tailnet is joined; the key is not in the journal and on no command line")

    # ...and the other way in: a login link. The wait for the login is a unit of its own.
    c.call("/admin/api/tailscale/down", {})
    t0 = time.time()
    code, r = c.call("/admin/api/tailscale/login", {"ssh": 1})
    check(r.get("ok") and r["tailscale"]["login_url"].startswith("https://login.tailscale.com/") and time.time() - t0 < 8
          and "tailscale up --reset --ssh --timeout=15m" in open("/opt/ts/log").read(),
          "joining with a login link: the link comes back at once, the waiting is systemd's")
    with open("/opt/ts/ts_state", "w") as f:
        f.write("Running\n")
    code, r = c.call("/admin/api/system")
    check(r["tailscale"]["state"] == "connected" and r["tailscale"]["ssh"] is True and r["tailscale"]["login_url"] == "",
          "after the login in the browser the page shows the box on the tailnet, with Tailscale SSH")

    print("a setup that cannot work: no sound card")
    form = {"role": "duplex", "audio": "none", "board": "none", "reflector.host": "127.0.0.1:5300",
            "reflector.callsign": "ON0TST", "reflector.default_tg": "8", "radio.type": "none",
            "radio.freq_rx": "431.2000", "radio.freq_tx": "438.8000", "ident.callsign": "ON0TST"}
    code, r = c.call("/admin/api/setup", form)
    check(r == {"ok": True, "role": "duplex", "reboot": False}, "the setup is taken")
    check(wait_for(15, lambda: state("tailchaser-setup") == "inactive")
          and state("tailchaser-duplex", "is-enabled") == "enabled" and state("tailchaser-setup", "is-enabled") == "disabled"
          and os.path.exists(f"{ETC}/.setup-pending"),
          "tailchaser-duplex is enabled and started; the setup pages have stopped")
    t0 = time.time()
    back = wait_for(160, lambda: state("tailchaser-setup") == "active" and role() == "setup")
    took = time.time() - t0
    check(back and took < 60, f"the program is started again and again: the setup pages are back after {took:.0f} s, not two minutes")
    check(back
          and state("tailchaser-duplex", "is-enabled") == "disabled" and state("tailchaser-duplex") in ("inactive", "failed")
          and not os.path.exists(f"{ETC}/.setup-pending"),
          "it does not come up: it is stopped and disabled, and the setup pages are back")
    c = Client(BASE)
    code, r = c.call("/admin/api/login", {"user": "admin", "pass": "a-better-password"})
    code, r = c.call("/admin/api/setup")
    check("did not start" in r.get("failed", "") and len(r["failed"].splitlines()) > 3,
          "...with what tailchaser-duplex said")
    print("       | " + "\n       | ".join(r.get("failed", "").splitlines()[-4:]))

    print("a setup that works (a file for a sound card)")
    code, text = c.call("/admin/api/setup/preview", dict(form, keep=1))
    conf = text.replace("alsa_device   = plughw:0", "alsa_device   = file:pause:3600000")
    code, r = c.call("/admin/api/setup", {"role": "duplex", "audio": "none", "board": "none", "conf": conf})
    check(r.get("ok") is True, "the setup is taken")
    check(wait_for(30, lambda: state("tailchaser-duplex") == "active" and role() == "duplex")
          and state("tailchaser-setup") == "inactive",
          "tailchaser-duplex is up, on the same port; the setup pages have stopped")
    check(wait_for(60, lambda: not os.path.exists(f"{ETC}/.setup-pending")) and state("tailchaser-duplex") == "active"
          and state("tailchaser-setup", "is-enabled") == "disabled",
          "it stays up: the setup is over")
    d = Client(BASE)
    code, r = d.call("/admin/api/login", {"user": "admin", "pass": "a-better-password"})
    check(code == 200 and r["must_change"] is False, "the password of the setup logs in to the program's admin portal")
    prot = sh("systemctl show -p ProtectSystem -p ProtectHome -p NoNewPrivileges tailchaser-duplex").stdout.split()
    code, r = d.call("/admin/api/system")
    check(sorted(prot) == ["NoNewPrivileges=no", "ProtectHome=yes", "ProtectSystem=strict"] and r.get("ok")
          and r["ssh"]["keys"][0]["fingerprint"] == fp and r["tailscale"]["state"] == "connected",
          "from the program's sandbox (ProtectSystem=strict, ProtectHome=yes) the helper still answers")
    code, r = d.call("/admin/api/ssh/remove", {"fingerprint": fp})
    check(r.get("ok") and r["ssh"]["keys"] == [] and open("/home/sysop/.ssh/authorized_keys").read() == "",
          "...and changes sysop's keys, which the program itself cannot see")
    code, r = d.call("/admin/api/tailscale/down", {})
    check(r.get("ok") and state("tailscaled") == "inactive" and state("tailscaled", "is-enabled") == "disabled",
          "leaving the tailnet switches Tailscale off")
    code, r = d.call("/admin/api/config")
    code2, r2 = d.call("/admin/api/config", {"conf": r.replace("hang_ms       = ", "hang_ms = 900 #")})
    check(code == 200 and r2.get("ok") is True and "hang_ms = 900" in open(f"{ETC}/duplex.conf").read(),
          "the configuration the setup wrote can be edited and saved in the portal")
    code, r = d.call("/admin/api/setup/again", {"pass": "a-better-password"})
    check(r.get("ok") and wait_for(30, lambda: state("tailchaser-setup") == "active" and role() == "setup")
          and state("tailchaser-duplex") == "inactive" and state("tailchaser-duplex", "is-enabled") == "disabled"
          and state("tailchaser-setup", "is-enabled") == "enabled",
          "set up again: the program stops and is disabled, the setup pages are back")
    r = sh("TAILCHASER_HELPER_TEST_ROOT=/tmp/x /usr/local/lib/tailchaser/tailchaser-helper setup-apply duplex none none </dev/null")
    check(r.returncode == 1 and not os.path.exists("/tmp/x/etc"), "root's helper does not look at the test variable")
    if failed:
        print(f"{failed} check(s) FAILED")
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
