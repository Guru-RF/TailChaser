#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
# TailChaser: build a ready-to-write SD card image for the Raspberry Pi.
#
#   sudo image/build.sh
#
# It takes the current Raspberry Pi OS Lite (64-bit, Debian 13 "Trixie"),
# builds and installs TailChaser in it from this source tree (customize.sh,
# which runs inside the image), and writes
#
#   image/out/tailchaser-<version>-rpi-arm64.img.xz
#   image/out/tailchaser-<version>-rpi-arm64.img.xz.sha256
#
# The image runs none of the five programs yet. It serves the setup pages on
# http://tailchaser.local:8080/admin (tailchaser-setup): there the owner says
# what the box is, and it starts. README.md, "The ready-made image".
#
# Needs, on the Linux machine that builds:
#   - root (it attaches loop devices, mounts and chroots);
#   - curl, xz, sfdisk and losetup (util-linux), e2fsck and resize2fs
#     (e2fsprogs), tar, sha256sum (coreutils).
#     Debian/Ubuntu:  apt install curl xz-utils fdisk e2fsprogs
#   - on anything but an arm64 machine: qemu-user-static with binfmt_misc, so
#     that the arm64 programs inside the image can run.
#     Debian/Ubuntu:  apt install qemu-user-static binfmt-support
#     Arch:           pacman -S qemu-user-static qemu-user-static-binfmt
#     Fedora:         dnf install qemu-user-static
#   - about 8 GB of free disk space in image/work, and the network (the base
#     image, Debian packages, Tailscale's package).
# An arm64 machine builds in a few minutes; under emulation it takes several
# times that. In a container it needs --privileged (loop devices).
#
# Environment:
#   TAILCHASER_HOSTNAME=tailchaser
#   TAILCHASER_GROW_MB=1536         room added to the root filesystem
#   TAILCHASER_CLOUD_INIT=1         0 switches cloud-init off (see customize.sh)
#   TAILCHASER_WIFI=0               1 leaves Wi-Fi and Bluetooth as Raspberry Pi OS has them
#   TAILCHASER_BASE_URL=url         a base image other than the latest (.img.xz, with a .sha256 beside it)
#   TAILCHASER_BASE_IMAGE=file      a base image that is already here (.img or .img.xz, not verified)
#   TAILCHASER_REPO=url             what "origin" of /opt/tailchaser points to
#   TAILCHASER_ZERO_FILL=1          overwrite free space with zeros (smaller .xz where fstrim does not work)
#   TAILCHASER_KEEP_IMG=1           keep the uncompressed image in image/work
#   TAILCHASER_XZ_LEVEL=6
#   TAILCHASER_WORK, TAILCHASER_OUT other directories for image/work and image/out
#
# What is in the image is in customize.sh.

set -Eeuo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
SRC=$(dirname "$HERE")

LATEST_URL=https://downloads.raspberrypi.com/raspios_lite_arm64_latest
REPO_URL=${TAILCHASER_REPO:-https://github.com/Guru-RF/TailChaser.git}
WIFI=${TAILCHASER_WIFI:-0}
HOSTNAME_NEW=${TAILCHASER_HOSTNAME:-tailchaser}
GROW_MB=${TAILCHASER_GROW_MB:-1536}
CLOUD_INIT=${TAILCHASER_CLOUD_INIT:-1}
BASE_URL=${TAILCHASER_BASE_URL:-}
BASE_IMAGE=${TAILCHASER_BASE_IMAGE:-}
ZERO_FILL=${TAILCHASER_ZERO_FILL:-0}
KEEP_IMG=${TAILCHASER_KEEP_IMG:-0}
XZ_LEVEL=${TAILCHASER_XZ_LEVEL:-6}
WORK=${TAILCHASER_WORK:-$HERE/work}
OUT=${TAILCHASER_OUT:-$HERE/out}

VERSION=""
NAME=""
IMG=""
MNT=$WORK/mnt
BASE=""            # the base image file
BOOTDEV=""         # loop device of the firmware (FAT) partition
ROOTDEV=""         # loop device of the root filesystem
QEMU_COPY=""       # an emulator copied into the image, to be removed again
MADE_POLICY=0      # we put a policy-rc.d into the image

step() { printf '\n==> %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
warn() { printf '    warning: %s\n' "$*" >&2; }
die()  { printf '\nbuild.sh: %s\n' "$*" >&2; exit 1; }

# --- getting out again -----------------------------------------------------------------------------

# Unmounts everything under $MNT and lets go of loop devices that were never
# mounted. Safe to call at any moment and more than once.
detach() {
    if mountpoint -q "$MNT" 2>/dev/null; then
        sync
        umount -R "$MNT" 2>/dev/null ||
            { sleep 2; umount -R "$MNT" 2>/dev/null; } ||
            umount -R -l "$MNT" 2>/dev/null || true
    fi
    if [ -n "$ROOTDEV" ]; then losetup -d "$ROOTDEV" 2>/dev/null || true; fi
    if [ -n "$BOOTDEV" ]; then losetup -d "$BOOTDEV" 2>/dev/null || true; fi
    ROOTDEV=""
    BOOTDEV=""
}

on_exit() {
    local rc=$?
    trap - EXIT
    set +e
    detach
    if [ "$rc" -ne 0 ]; then
        printf '\nbuild.sh: failed (exit %s). Nothing is left mounted.\n' "$rc" >&2
    fi
    exit "$rc"
}

on_error() {
    printf '\nbuild.sh: stopped at line %s: %s (exit %s)\n' "$2" "$3" "$1" >&2
}

# --- 0. the machine ---------------------------------------------------------------------------------

preflight() {
    [ "$(id -u)" -eq 0 ] || die "this has to run as root: sudo image/build.sh"
    [ "$(uname -s)" = Linux ] || die "this needs Linux"
    local c
    local -a missing=()
    for c in curl xz sfdisk losetup mount umount mountpoint unshare e2fsck resize2fs truncate tar sha256sum chroot awk sed; do
        command -v "$c" >/dev/null 2>&1 || missing+=("$c")
    done
    [ ${#missing[@]} -eq 0 ] || die "missing on this machine: ${missing[*]} (the top of this file says what to install)"

    [ -f "$SRC/Makefile" ] && [ -f "$SRC/bootstrap.sh" ] && [ -f "$HERE/customize.sh" ] ||
        die "$SRC is not the TailChaser source tree"
    [[ $HOSTNAME_NEW =~ ^[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?$ ]] ||
        die "TAILCHASER_HOSTNAME=$HOSTNAME_NEW is not a host name"
    [[ $GROW_MB =~ ^[0-9]+$ ]] || die "TAILCHASER_GROW_MB=$GROW_MB is not a number"

    # The version as the Makefile makes it. The tree may belong to somebody
    # else than root (sudo): git is told that it may look.
    VERSION=$(git -c safe.directory='*' -C "$SRC" describe --tags --always --dirty 2>/dev/null ||
        cat "$SRC/VERSION" 2>/dev/null || echo dev)
    VERSION=$(printf '%s' "$VERSION" | tr -cd 'A-Za-z0-9._-')
    [ -n "$VERSION" ] || die "no version"
    NAME=tailchaser-$VERSION-rpi-arm64
    IMG=$WORK/$NAME.img
}

# All mounts are made in a mount namespace of our own: the rest of the machine
# never sees them, and they are gone when this script is, however it ends.
private_mounts() {
    if [ "${TAILCHASER_BUILD_NS:-0}" != 1 ]; then
        TAILCHASER_BUILD_NS=1 exec unshare --mount --propagation private -- \
            bash "$HERE/build.sh" "$@"
    fi
}

# --- 1. the base image ------------------------------------------------------------------------------

fetch_base() {
    step "Base image"
    mkdir -p "$WORK"
    if [ -n "$BASE_IMAGE" ]; then
        [ -f "$BASE_IMAGE" ] || die "TAILCHASER_BASE_IMAGE=$BASE_IMAGE: no such file"
        BASE=$BASE_IMAGE
        info "$BASE (as given, not verified)"
        return 0
    fi

    local url=$BASE_URL file want have
    local -a quiet=(-sS)
    if [ -t 2 ]; then quiet=(-#); fi
    if [ -z "$url" ]; then
        # The "latest" address redirects to the image of the day.
        url=$(curl -fsSLI -o /dev/null -w '%{url_effective}' "$LATEST_URL") ||
            die "could not ask $LATEST_URL where the latest image is"
    fi
    file=${url##*/}
    case $file in
    *.img.xz) ;;
    *) die "expected an .img.xz, got $url" ;;
    esac
    case $file in
    *trixie*) ;;
    *) warn "$file is not a Trixie image; this script and customize.sh were written for Trixie" ;;
    esac
    info "$url"

    want=$(curl -fsSL "$url.sha256" | awk 'NR == 1 { print $1 }') || die "could not get $url.sha256"
    [[ $want =~ ^[0-9a-f]{64}$ ]] || die "$url.sha256 holds no SHA-256"

    if [ -f "$WORK/$file" ] && [ "$(sha256sum "$WORK/$file" | cut -d' ' -f1)" = "$want" ]; then
        info "already here, SHA-256 verified"
    else
        curl -fL "${quiet[@]}" --retry 3 --retry-delay 5 -o "$WORK/$file.part" "$url" || die "download failed"
        have=$(sha256sum "$WORK/$file.part" | cut -d' ' -f1)
        if [ "$have" != "$want" ]; then
            rm -f "$WORK/$file.part"
            die "SHA-256 of the download is $have, published is $want"
        fi
        mv -f "$WORK/$file.part" "$WORK/$file"
        info "downloaded, SHA-256 verified"
    fi
    BASE=$WORK/$file
}

# --- 2. unpack, grow, attach -------------------------------------------------------------------------

# "START SECTORS" of partition $1 of the image, in 512-byte sectors.
geometry() {
    sfdisk -d "$IMG" | grep ': start=' | sed -n "${1}p" |
        sed -E 's/.*start= *([0-9]+), *size= *([0-9]+).*/\1 \2/'
}

prepare_image() {
    step "Image"
    local free_kb
    free_kb=$(df -Pk "$WORK" | awk 'NR == 2 { print $4 }')
    if [ "${free_kb:-0}" -lt $((8 * 1024 * 1024)) ]; then
        warn "less than 8 GB free in $WORK; this may not fit"
    fi

    rm -f "$IMG"
    case $BASE in
    *.xz) xz -dc "$BASE" >"$IMG" ;;
    *) cp --sparse=always "$BASE" "$IMG" ;;
    esac

    # More room: the file grows, the root partition (the second, the last) takes
    # what was added. The partition table keeps its identifier, which is what
    # root=PARTUUID= in cmdline.txt and /etc/fstab go by. On the first boot the
    # stock system grows partition and filesystem once more, to the whole card.
    truncate -s "+${GROW_MB}M" "$IMG"
    echo ', +' | sfdisk --quiet --no-reread --no-tell-kernel -N 2 "$IMG" >/dev/null

    [ "$(sfdisk -d "$IMG" | grep -c ': start=')" -eq 2 ] ||
        die "the base image does not have two partitions; this script needs a look"
    local s1 z1 s2 z2 rc=0
    read -r s1 z1 <<<"$(geometry 1)"
    read -r s2 z2 <<<"$(geometry 2)"
    [[ "$s1 $z1 $s2 $z2" =~ ^[0-9]+\ [0-9]+\ [0-9]+\ [0-9]+$ ]] || die "could not read the partition table of $IMG"

    # One loop device per partition, by offset: no partition scanning, no
    # waiting for device nodes, the same in a container and on a desktop.
    BOOTDEV=$(losetup --find --show --offset $((s1 * 512)) --sizelimit $((z1 * 512)) "$IMG") ||
        die "no loop device (in a container this needs --privileged)"
    ROOTDEV=$(losetup --find --show --offset $((s2 * 512)) --sizelimit $((z2 * 512)) "$IMG") ||
        die "no loop device (in a container this needs --privileged)"

    e2fsck -fy "$ROOTDEV" >/dev/null 2>&1 || rc=$?
    [ "$rc" -le 1 ] || die "e2fsck found the root filesystem of the base image damaged (exit $rc)"
    resize2fs "$ROOTDEV" >/dev/null 2>&1 || die "resize2fs failed"
    info "$(basename "$IMG"): $(($(stat -c %s "$IMG") / 1024 / 1024)) MB, root filesystem $((z2 / 2048)) MB"
}

mount_image() {
    step "Mount"
    mkdir -p "$MNT"
    mount "$ROOTDEV" "$MNT"
    [ -d "$MNT/boot/firmware" ] || die "the base image has no /boot/firmware; this script needs a look"
    mount "$BOOTDEV" "$MNT/boot/firmware"
    # The loop devices are told to go as soon as nothing uses them any more
    # (the kernel detaches a busy one lazily, at the unmount), so none is left
    # behind even if this script is killed. From here on they are not ours to
    # detach again: by then the numbers may be somebody else's.
    losetup -d "$ROOTDEV" "$BOOTDEV" 2>/dev/null || true
    ROOTDEV=""
    BOOTDEV=""

    mount -t proc proc "$MNT/proc"
    mount -t sysfs -o ro sysfs "$MNT/sys"
    mount --bind /dev "$MNT/dev"
    mount --bind /dev/pts "$MNT/dev/pts"
    mount -t tmpfs -o mode=0755 tmpfs "$MNT/run"
    mount -t tmpfs -o mode=1777 tmpfs "$MNT/tmp"

    # Name resolution inside: this machine's, laid over the image's file
    # without changing it.
    if [ -f "$MNT/etc/resolv.conf" ] && [ ! -L "$MNT/etc/resolv.conf" ]; then
        cp -L /etc/resolv.conf "$WORK/resolv.conf"
        mount --bind "$WORK/resolv.conf" "$MNT/etc/resolv.conf"
    else
        warn "/etc/resolv.conf of the image is not a plain file; name resolution inside may fail"
    fi

    # The first boot gives the card an identifier of its own and rewrites
    # cmdline.txt and fstab to match. That only works while they agree now.
    local diskid
    diskid=$(sfdisk -d "$IMG" | sed -n 's/^label-id: *0x//p')
    grep -q "root=PARTUUID=$diskid-02" "$MNT/boot/firmware/cmdline.txt" ||
        die "cmdline.txt of the base image does not say root=PARTUUID=$diskid-02; this script needs a look"
    info "$MNT"
}

# --- 3. running things inside ------------------------------------------------------------------------

in_image() {
    chroot "$MNT" /usr/bin/env -i \
        HOME=/root TERM="${TERM:-dumb}" LC_ALL=C DEBIAN_FRONTEND=noninteractive \
        PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
        "$@"
}

prepare_chroot() {
    step "Chroot"
    local arch f=/proc/sys/fs/binfmt_misc/qemu-aarch64 interp
    arch=$(uname -m)
    case $arch in
    aarch64 | arm64)
        info "arm64 machine: the image's programs run as they are"
        ;;
    *)
        if [ ! -e "$f" ] || ! grep -q '^enabled' "$f"; then
            die "this is a $arch machine and nothing is set up to run arm64 programs on it.
    Install the static QEMU user emulator and its binfmt_misc registration:
      Debian/Ubuntu:  apt install qemu-user-static binfmt-support
      Arch:           pacman -S qemu-user-static qemu-user-static-binfmt
      Fedora:         dnf install qemu-user-static
    and check that $f exists and says 'enabled'."
        fi
        if grep -q '^flags:.*F' "$f"; then
            info "$arch machine: arm64 programs run through QEMU (binfmt_misc)"
        else
            # Without the F flag the kernel looks for the emulator inside the
            # chroot, under the same path.
            interp=$(sed -n 's/^interpreter //p' "$f")
            [ -x "$interp" ] || die "binfmt_misc names $interp as the emulator, which is not there"
            if [ ! -e "$MNT$interp" ]; then
                mkdir -p "$MNT$(dirname "$interp")"
                cp "$interp" "$MNT$interp"
                QEMU_COPY=$MNT$interp
            fi
            info "$arch machine: arm64 programs run through $interp, copied into the image for now"
        fi
        ;;
    esac
    in_image /bin/true ||
        die "cannot run a program inside the image. On a machine that is not arm64 this needs
    qemu-user-static (the static build) registered with binfmt_misc."

    # Packages must not start their services in here.
    if [ ! -e "$MNT/usr/sbin/policy-rc.d" ]; then
        printf '#!/bin/sh\nexit 101\n' >"$MNT/usr/sbin/policy-rc.d"
        chmod 0755 "$MNT/usr/sbin/policy-rc.d"
        MADE_POLICY=1
    fi
}

# --- 4. TailChaser -----------------------------------------------------------------------------------

copy_source() {
    step "Source"
    rm -rf "$MNT/opt/tailchaser"
    mkdir -p "$MNT/opt/tailchaser"
    tar -C "$SRC" \
        --exclude=./.git --exclude=./.claude --exclude='./tailchaser-*' --exclude='*.o' --exclude='*.d' \
        --exclude=./src/admin_page.h --exclude='./config/*.conf' \
        --exclude=./image/work --exclude=./image/out --exclude='*.pyc' --exclude=__pycache__ \
        -cf - . | tar -C "$MNT/opt/tailchaser" --no-same-owner -xf -
    chmod -R a+rX,go-w "$MNT/opt/tailchaser"
    # Without git in the tree the Makefile takes the version from this file.
    printf '%s\n' "$VERSION" >"$MNT/opt/tailchaser/VERSION"
    info "$SRC -> /opt/tailchaser (version $VERSION)"
}

run_customize() {
    step "customize.sh (inside the image)"
    in_image TAILCHASER_IMAGE=1 TAILCHASER_HOSTNAME="$HOSTNAME_NEW" TAILCHASER_CLOUD_INIT="$CLOUD_INIT" \
        TAILCHASER_WIFI="$WIFI" bash /opt/tailchaser/image/customize.sh ||
        die "customize.sh failed inside the image (the lines above say where)"
}

# /opt/tailchaser becomes a git checkout with GitHub as its origin, so that a
# node made from the image is updated like any other: git pull there, then
# sudo ./bootstrap.sh <role>. Done with the image's own git, which
# customize.sh has installed. When this
# source tree is a git checkout itself, its commit comes along, so git in the
# image knows which files it has; without one the first update fetches all.
#
# This tree may belong to somebody else than root (sudo, a CI runner), and git
# refuses to read such a repository unless told that it may (safe.directory).
# That has to stand in a configuration file: what is given with -c does not
# reach the program that serves the fetch. The file lies in the image's /tmp,
# which is not part of the image.
make_checkout() {
    step "Git checkout"
    printf '[safe]\n\tdirectory = *\n' >"$MNT/tmp/gitconfig"
    local -a g=(GIT_CONFIG_GLOBAL=/tmp/gitconfig
        git -c init.defaultBranch=main -c advice.detachedHead=false -C /opt/tailchaser)
    in_image "${g[@]}" init -q
    in_image "${g[@]}" remote add origin "$REPO_URL"
    if [ -e "$SRC/.git" ] && mount --bind "$SRC" "$MNT/mnt" 2>/dev/null; then
        if in_image "${g[@]}" fetch -q --depth 1 file:///mnt HEAD 2>/dev/null &&
            in_image "${g[@]}" update-ref --no-deref HEAD FETCH_HEAD &&
            in_image "${g[@]}" reset -q; then
            info "at $(in_image "${g[@]}" rev-parse --short HEAD), origin $REPO_URL"
        else
            info "origin $REPO_URL (no commit to start from here; the first update fetches one)"
        fi
        umount "$MNT/mnt"
    else
        info "origin $REPO_URL (this tree is not a git checkout; the first update fetches a commit)"
    fi
    rm -f "$MNT/tmp/gitconfig"
}

# --- 5. tidy, close, compress --------------------------------------------------------------------------

tidy() {
    step "Tidy"
    in_image apt-get clean
    find "$MNT/var/lib/apt/lists" -mindepth 1 -delete 2>/dev/null || true
    rm -f "$MNT"/etc/ssh/ssh_host_*                # the first boot makes its own
    rm -rf "$MNT"/root/.cache "$MNT"/root/.bash_history "$MNT"/var/tmp/*
    rm -f "$MNT"/var/cache/debconf/*-old "$MNT"/var/lib/dpkg/*-old
    if [ "$MADE_POLICY" = 1 ]; then rm -f "$MNT/usr/sbin/policy-rc.d"; fi
    if [ -n "$QEMU_COPY" ]; then rm -f "$QEMU_COPY"; fi

    [ "$(cat "$MNT/etc/machine-id")" = uninitialized ] || die "/etc/machine-id is not 'uninitialized' (customize.sh)"
    grep -q ' resize' "$MNT/boot/firmware/cmdline.txt" ||
        warn "cmdline.txt has lost 'resize': the first boot will not grow the root filesystem"
    info "cmdline.txt: $(head -n 1 "$MNT/boot/firmware/cmdline.txt")"
    info "root filesystem: $(df -Ph "$MNT" | awk 'NR == 2 { print $3 " used, " $4 " free" }')"

    # Free blocks become holes in the image file (or zeros), which xz packs to
    # next to nothing.
    fstrim "$MNT" 2>/dev/null || true
    if [ "$ZERO_FILL" = 1 ]; then
        info "zero-filling free space"
        dd if=/dev/zero of="$MNT/zero.fill" bs=4M status=none 2>/dev/null || true
        rm -f "$MNT/zero.fill"
    fi
}

compress() {
    step "Compress"
    mkdir -p "$OUT"
    local out=$OUT/$NAME.img.xz
    xz -T0 "-$XZ_LEVEL" -c "$IMG" >"$out.part"
    mv -f "$out.part" "$out"
    (cd "$OUT" && sha256sum "$NAME.img.xz" >"$NAME.img.xz.sha256")
    if [ "$KEEP_IMG" != 1 ]; then rm -f "$IMG"; fi
    # Built with sudo: hand the results to whoever called.
    if [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
        chown "$SUDO_UID:$SUDO_GID" "$OUT" "$out" "$out.sha256" 2>/dev/null || true
        chown -R "$SUDO_UID:$SUDO_GID" "$WORK" 2>/dev/null || true
    fi
    printf '\n%s  (%s MB)\n%s\n' "$out" "$(($(stat -c %s "$out") / 1024 / 1024))" "$(cat "$out.sha256")"
}

main() {
    trap 'on_error "$?" "$LINENO" "$BASH_COMMAND"' ERR
    preflight
    private_mounts "$@"
    trap on_exit EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM

    fetch_base
    prepare_image
    mount_image
    prepare_chroot
    copy_source
    run_customize
    make_checkout
    tidy
    step "Unmount"
    detach
    compress
}

main "$@"
