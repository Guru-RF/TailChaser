# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
# The machine tests/system.sh rehearses on: Debian Trixie (what the ready-made
# image is built on) with systemd as PID 1, sudo and an SSH server, and
# everything TailChaser needs to build.
ARG BASE=debian:trixie-slim
FROM ${BASE}
ENV DEBIAN_FRONTEND=noninteractive container=docker
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends \
        systemd systemd-sysv dbus procps curl ca-certificates sudo openssh-server \
        build-essential pkg-config libasound2-dev libopus-dev libgpiod-dev libssl-dev \
        python3 openssl >/dev/null \
 && rm -rf /var/lib/apt/lists/* \
 && systemctl mask getty.target console-getty.service systemd-logind.service \
        systemd-udevd.service systemd-udev-trigger.service >/dev/null 2>&1 \
 && systemctl disable ssh.service >/dev/null 2>&1
STOPSIGNAL SIGRTMIN+3
# Docker hands an unprivileged container its cgroup tree read-only; systemd
# needs to write to it.
CMD ["/bin/sh", "-c", "mount -o remount,rw /sys/fs/cgroup 2>/dev/null; exec /sbin/init"]
