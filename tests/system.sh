#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
# TailChaser — the ready-made image's first setup, rehearsed on a throw-away
# machine: a container with Debian Trixie and systemd as PID 1.
#
#   sh tests/system.sh
#
# tests/setup.py runs the setup pages and the helper as an ordinary user, with
# stand-ins for systemctl. This runs them where they really run: the real
# units and their sandbox, the real sudo rule, the helper as root, systemd
# starting and stopping the programs.
#
#   * the setup pages are up on a box with no configuration (tailchaser-setup.service)
#   * from them, through sudo: an SSH key for the login user (and the SSH
#     server is switched on), a tailnet joined (a stand-in for the tailscale
#     command)
#   * a setup that cannot work — tailchaser-duplex without a sound card — is
#     taken back after two minutes, and the pages say why
#   * a setup that works: tailchaser-duplex is enabled and started, the setup
#     pages stop, the same password logs in
#   * from the program's own unit (ProtectSystem, ProtectHome): the helper
#     still works; "set up again" brings the setup pages back
#
# What it cannot show is the hardware and the image itself: there is no sound
# card, no GPIO and no config.txt in the container. tailchaser-duplex runs
# there with bench audio.
#
# Needs Docker. About five minutes. Not part of `make check`.
set -eu
cd "$(dirname "$0")/.."

BASE=${BASE:-debian:trixie-slim}
IMAGE=tailchaser-system-test:$(echo "$BASE" | tr -c 'A-Za-z0-9_.\n-' '-')
NAME=tailchaser-system-$$

echo "building the test machine ($BASE + systemd) ..."
docker build -q --build-arg BASE="$BASE" -t "$IMAGE" tests/system >/dev/null
docker run -d --name "$NAME" --hostname tailchaser \
    --cap-add SYS_ADMIN --cap-add SYS_NICE --cap-add SYS_RESOURCE \
    --security-opt seccomp=unconfined \
    --tmpfs /run --tmpfs /run/lock --tmpfs /tmp:exec \
    -v "$PWD":/src:ro "$IMAGE" >/dev/null
trap 'docker rm -f "$NAME" >/dev/null 2>&1 || true' EXIT INT TERM

for _ in $(seq 1 60); do
    case "$(docker exec "$NAME" systemctl is-system-running 2>/dev/null || true)" in
        running|degraded) break ;;
    esac
    sleep 0.5
done

if docker exec "$NAME" python3 /src/tests/system/run.py; then
    exit 0
fi
echo "--- the journal ---"
docker exec "$NAME" journalctl --no-pager -n 80 -u tailchaser-setup -u tailchaser-duplex -u tailchaser-setup-check || true
exit 1
