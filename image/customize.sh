#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
# TailChaser: what makes the SD card image out of "Raspberry Pi OS Lite". Runs
# inside the image (build.sh chroots into it), never on a running system.
#
# The aim: write the card, plug in the network cable, power on, and the setup
# pages are at http://tailchaser.local:8080/admin. Nothing asks a question on
# the first boot, nothing transmits, and nobody can log in until the owner
# adds an SSH key on those pages.
#
# Left exactly as Raspberry Pi OS ships it, because it works unattended:
#   - the first boot grows the root partition and filesystem to the whole
#     card and gives the card a disk identifier of its own ("resize" in
#     cmdline.txt);
#   - the first boot makes the SSH host keys;
#   - Ethernet with DHCP (NetworkManager);
#   - keyboard, locale, time zone: a repeater has no screen, and its clock for
#     the identification on the hour is the system's (UTC until set).

set -Eeuo pipefail
trap 'printf "\ncustomize.sh: stopped at line %s: %s\n" "$LINENO" "$BASH_COMMAND" >&2' ERR

[ "${TAILCHASER_IMAGE:-0}" = 1 ] ||
    { echo "customize.sh is for the image build only (image/build.sh runs it)" >&2; exit 1; }
[ "$(id -u)" -eq 0 ] || { echo "customize.sh: not root" >&2; exit 1; }

SRC=/opt/tailchaser
NEW_HOSTNAME=${TAILCHASER_HOSTNAME:-tailchaser}
CLOUD_INIT=${TAILCHASER_CLOUD_INIT:-1}
WIFI=${TAILCHASER_WIFI:-0}
SERVICE_USER=tailchaser     # runs the programs; no shell, no home
MAINT_USER=sysop            # logs in over SSH, with a key added on the admin pages
ROLES="simplex duplex receiver transmitter sdrreceiver"
CONFIG_TXT=/boot/firmware/config.txt
CMDLINE=/boot/firmware/cmdline.txt

info() { printf '    %s\n' "$*"; }
[ -f "$SRC/Makefile" ] || { echo "customize.sh: no source in $SRC" >&2; exit 1; }
[ -f "$CONFIG_TXT" ] && [ -f "$CMDLINE" ] || { echo "customize.sh: no $CONFIG_TXT / $CMDLINE" >&2; exit 1; }

# --- 1. packages ------------------------------------------------------------------------------------
#
# What bootstrap.sh installs to build, and what the box needs to be found and
# looked after: avahi for the name tailchaser.local, sudo and python3 for the
# helper of the admin pages, alsa-utils for alsamixer.

apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    build-essential pkg-config git ca-certificates curl \
    libasound2-dev libopus-dev libgpiod-dev libssl-dev \
    python3 sudo avahi-daemon alsa-utils openssh-server device-tree-compiler >/dev/null
info "packages installed"

# --- 2. Tailscale: installed, and down ------------------------------------------------------------
#
# From Tailscale's own package repository, so that apt keeps it up to date.
# It stays off until somebody joins a tailnet on the admin pages.

# shellcheck source=/dev/null
. /etc/os-release
curl -fsSL "https://pkgs.tailscale.com/stable/debian/${VERSION_CODENAME}.noarmor.gpg" \
    -o /usr/share/keyrings/tailscale-archive-keyring.gpg
curl -fsSL "https://pkgs.tailscale.com/stable/debian/${VERSION_CODENAME}.tailscale-keyring.list" \
    -o /etc/apt/sources.list.d/tailscale.list
grep -q 'signed-by=/usr/share/keyrings/tailscale-archive-keyring.gpg' /etc/apt/sources.list.d/tailscale.list ||
    { echo "customize.sh: Tailscale's package list does not name its key" >&2; exit 1; }
apt-get update -qq
apt-get install -y -qq tailscale >/dev/null
systemctl disable tailscaled.service >/dev/null 2>&1 || true
info "Tailscale $(dpkg-query -W -f='${Version}' tailscale) installed, off"

# --- 3. the users -----------------------------------------------------------------------------------
#
# "tailchaser" runs the programs, as on a node set up with bootstrap.sh.
# "sysop" is for looking after the box over SSH. Its password is locked: the
# only way in is a key, added on the admin pages (which also switch the SSH
# server on). With a key it may use sudo, like the first user of a stock
# Raspberry Pi OS.

id "$SERVICE_USER" >/dev/null 2>&1 ||
    useradd --system --no-create-home --shell /usr/sbin/nologin "$SERVICE_USER"
getent group gpio >/dev/null || groupadd --system gpio
usermod -aG audio,gpio,dialout "$SERVICE_USER"
! getent group plugdev >/dev/null || usermod -aG plugdev "$SERVICE_USER"

id "$MAINT_USER" >/dev/null 2>&1 || useradd --create-home --shell /bin/bash "$MAINT_USER"
usermod -aG sudo,audio,gpio,dialout "$MAINT_USER"
passwd -l "$MAINT_USER" >/dev/null
[ "$(passwd -S "$MAINT_USER" | awk '{ print $2 }')" = L ] ||
    { echo "customize.sh: the password of $MAINT_USER is not locked" >&2; exit 1; }
printf '%s ALL=(ALL) NOPASSWD: ALL\n' "$MAINT_USER" >/etc/sudoers.d/010-tailchaser-sysop
chmod 0440 /etc/sudoers.d/010-tailchaser-sysop
visudo -cf /etc/sudoers.d/010-tailchaser-sysop >/dev/null
info "users: $SERVICE_USER (the programs), $MAINT_USER (SSH, password locked)"

# --- 4. TailChaser ------------------------------------------------------------------------------------
#
# All five programs and their units, none enabled: the setup pages enable the
# one that is chosen. Plus what the admin pages need to look after the box
# (make install-system): the helper, its sudo rule, tailchaser-setup.

make -C "$SRC" clean >/dev/null
make -C "$SRC" -j"$(nproc)" >/dev/null
make -C "$SRC" install >/dev/null
make -C "$SRC" install-system SSH_USER="$MAINT_USER" >/dev/null
make -C "$SRC" clean >/dev/null
install -d -m 700 -o "$SERVICE_USER" -g "$SERVICE_USER" /var/lib/tailchaser
chmod +x "$SRC/bootstrap.sh"
for r in $ROLES; do
    [ -x "/usr/local/sbin/tailchaser-$r" ] && [ -f "/etc/systemd/system/tailchaser-$r.service" ] ||
        { echo "customize.sh: tailchaser-$r was not installed" >&2; exit 1; }
    systemctl disable "tailchaser-$r.service" >/dev/null 2>&1 || true
done
[ -s /boot/firmware/overlays/tailchaser-audiosense.dtbo ] ||
    { echo "customize.sh: the overlay for the TLV320 audio module was not built" >&2; exit 1; }
/usr/local/sbin/tailchaser-setup -h >/dev/null 2>&1 ||
    { echo "customize.sh: tailchaser-setup does not run" >&2; exit 1; }
systemctl enable tailchaser-setup.service tailchaser-setup-check.service >/dev/null 2>&1
info "TailChaser $(cat "$SRC/VERSION" 2>/dev/null || echo '?') installed; the setup pages start at boot"

# --- 5. the firmware: UART, sound, no Wi-Fi --------------------------------------------------------
#
# As bootstrap.sh does on a node: the serial port is the SA818's (no console
# on it), the Pi's own audio is off so that the radio's sound card is the
# first one. Which sound card it is, is asked on the setup pages; they add its
# overlay here.
#
# Wi-Fi and Bluetooth: a repeater is on a cable. The Wi-Fi radio is switched
# off by the firmware (disable-wifi). Bluetooth is left to the firmware as it
# is — its overlay (disable-bt) would also move the serial port to the other
# UART — and its services are masked, so nothing ever switches the radio on.

sed -i 's/^dtparam=audio=on/dtparam=audio=off/' "$CONFIG_TXT"
grep -q 'vc4-kms-v3d,noaudio' "$CONFIG_TXT" ||
    sed -i 's/^dtoverlay=vc4-kms-v3d$/dtoverlay=vc4-kms-v3d,noaudio/' "$CONFIG_TXT"
sed -i -E -e 's/[[:space:]]*console=serial0,[0-9]+//g' -e 's/^[[:space:]]+//' "$CMDLINE"
grep -qw quiet "$CMDLINE" || sed -i '1 s/$/ quiet/' "$CMDLINE"
systemctl disable serial-getty@ttyS0.service >/dev/null 2>&1 || true
{
    printf '\n# --- TailChaser image ---\n[all]\nenable_uart=1\n'
    if [ "$WIFI" != 1 ]; then printf '# A repeater is on a cable. Take this line out for Wi-Fi.\ndtoverlay=disable-wifi\n'; fi
    printf '# --- end of TailChaser image ---\n'
} >>"$CONFIG_TXT"
if [ "$WIFI" != 1 ]; then
    for u in wpa_supplicant.service bluetooth.service hciuart.service; do
        systemctl disable "$u" >/dev/null 2>&1 || true
        ln -sfn /dev/null "/etc/systemd/system/$u"
    done
    info "Wi-Fi off (disable-wifi), Bluetooth services masked"
fi
info "serial port free for the SA818, the Pi's own audio off"

# --- 6. no questions on the first boot ------------------------------------------------------------
#
# A stock image starts userconfig.service on the first boot: it asks for a
# keyboard layout, a user name and a password on the screen. Here there is
# nothing to ask, and no screen. Masked, and what goes with it removed: the
# SSH banner that says no user has been set up yet, and the wizard's state.

systemctl disable userconfig.service >/dev/null 2>&1 || true
ln -sfn /dev/null /etc/systemd/system/userconfig.service
rm -f /etc/ssh/sshd_config.d/rename_user.conf
rm -rf /var/lib/userconf-pi
rm -f /boot/firmware/userconf /boot/firmware/userconf.txt
info "first-boot wizard off"

# --- 7. SSH: off, and keys only -------------------------------------------------------------------
#
# Off until the first key is added on the admin pages (tailchaser-helper
# ssh-add switches it on). The stock switch stays as well — an empty file
# called "ssh" on the boot partition — and lets nobody in by itself: no user
# has a password, and passwords are not taken.

systemctl disable ssh.service ssh.socket >/dev/null 2>&1 || true
rm -f /boot/firmware/ssh /boot/firmware/ssh.txt
mkdir -p /etc/ssh/sshd_config.d
cat >/etc/ssh/sshd_config.d/10-tailchaser.conf <<'EOF'
# TailChaser image: log in with a key (added on the admin pages), never with a
# password, and not as root.
PasswordAuthentication no
KbdInteractiveAuthentication no
PermitRootLogin no
EOF

# systemd may, on a first boot, apply its presets, and a unit without a preset
# counts as "enable". These lines keep that right.
mkdir -p /etc/systemd/system-preset
cat >/etc/systemd/system-preset/00-tailchaser.preset <<'EOF'
# TailChaser image: what a "preset" may not switch on, and what it must.
disable ssh.service
disable ssh.socket
disable userconfig.service
disable tailscaled.service
disable tailchaser-simplex.service
disable tailchaser-duplex.service
disable tailchaser-receiver.service
disable tailchaser-transmitter.service
disable tailchaser-sdrreceiver.service
disable tailchaser-soundcard.service
enable tailchaser-setup.service
enable tailchaser-setup-check.service
EOF
info "SSH off, keys only"

# --- 8. host name, and where the pages are --------------------------------------------------------
#
# http://<name>.local:8080/admin is how the setup pages are found (avahi).
# A screen, when there is one, says so above the login prompt.

printf '%s\n' "$NEW_HOSTNAME" >/etc/hostname
if grep -q '^127\.0\.1\.1[[:space:]]' /etc/hosts; then
    sed -i "s/^127\.0\.1\.1[[:space:]].*/127.0.1.1\t\t$NEW_HOSTNAME/" /etc/hosts
else
    printf '127.0.1.1\t\t%s\n' "$NEW_HOSTNAME" >>/etc/hosts
fi
cat >/etc/issue <<'EOF'
TailChaser — \n

  The admin pages:  http://\n.local:8080/admin
                    http://\4:8080/admin

  Logging in here or over SSH needs a key, added on those pages (user sysop).

EOF
info "host name $NEW_HOSTNAME"

# --- 9. cloud-init --------------------------------------------------------------------------------
#
# Raspberry Pi OS configures itself on the first boot through cloud-init, from
# user-data and network-config on the boot partition. That is where Raspberry
# Pi Imager writes its settings (a host name, a user, an SSH key), so by
# default it stays. Without settings it does nothing that shows.
# TAILCHASER_CLOUD_INIT=0 switches it off for good.

if [ "$CLOUD_INIT" = 0 ] && [ -d /etc/cloud ]; then
    : >/etc/cloud/cloud-init.disabled
    info "cloud-init off"
else
    info "cloud-init as stock"
fi

# --- 10. every card is its own machine ------------------------------------------------------------
#
# /etc/machine-id holds the word "uninitialized", as in the stock image. An
# empty file would also get a fresh ID on the first boot, but systemd would
# not call that boot a first boot, and the stock services that grow the
# filesystem and make the SSH host keys would not run.

printf 'uninitialized\n' >/etc/machine-id
rm -f /var/lib/dbus/machine-id
rm -f /etc/ssh/ssh_host_*
rm -rf /var/lib/tailscale
info "machine-id: uninitialized"
