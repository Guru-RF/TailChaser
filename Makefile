# SPDX-License-Identifier: GPL-3.0-or-later — TailChaser, see LICENSE and AUTHORS
# TailChaser — one source tree, five programs (and tailchaser-setup, the first
# setup of a ready-made image in a browser):
#
#   tailchaser-simplex      simplex FM node on a reflector talkgroup
#   tailchaser-duplex       repeater, receiver and transmitter in one box
#   tailchaser-receiver     receive site of a split repeater
#   tailchaser-transmitter  transmit site of a split repeater
#   tailchaser-sdrreceiver  a receiver on a web SDR, to vote with
#
#   make                 release build of all five (on the Pi)
#   make debug           ASan/UBSan, -Og -g
#   make NOGPIO=1        build without libgpiod (desktop; file audio only)
#   make tools           vadtest, gatetest, dtmftest, agctest, ctcsstest (the detector, the gate,
#                        the DTMF decoder and the normaliser on WAV files)
#   make check           everything that needs no hardware: the migration script,
#                        the DTMF decoder and the gate on generated audio, the
#                        normaliser, then the programs end to end against
#                        stand-ins (needs python3 and the openssl command)
#   make interop REFLECTOR_IMAGE=<docker image>
#                        two nodes through a real svxreflector
#   make cutover         bootstrap.sh replace-svxlink / rollback and the service,
#                        rehearsed under systemd in a container (Docker, ~4 min)
#   make systemtest      the first setup of the ready-made image, Tailscale and SSH
#                        keys, rehearsed under systemd in a container (Docker, ~5 min)
#   sudo make image      the SD card image: image/build.sh
#   sudo make install [ROLE=simplex]     one role, or all five without ROLE
#   sudo make install-system [SSH_USER=name]
#                        Tailscale, SSH keys and the setup in the admin pages: the
#                        root helper, its sudo rule, tailchaser-setup (README, "The
#                        ready-made image"). image/build.sh does this for the image.
#
# Target: Raspberry Pi OS / Debian aarch64, Bookworm or Trixie. The GPIO layer
# exists twice — src/gpio.c for libgpiod 2.x (Trixie), src/gpio_v1.c for 1.x
# (Bookworm) — and the right one is picked from the installed library.

CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wno-unused-parameter \
           -Wno-overlength-strings
OPT     ?= -O2
PKGS    := alsa opus openssl
ifndef NOGPIO
PKGS    += libgpiod
endif

PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS) 2>/dev/null)
PKG_LIBS   := $(shell pkg-config --libs   $(PKGS) 2>/dev/null)

VERSION := $(shell git describe --tags --always --dirty 2>/dev/null || cat VERSION 2>/dev/null || echo dev)
CFLAGS  := $(CSTD) $(WARN) $(OPT) -D_GNU_SOURCE $(PKG_CFLAGS) -DTAILCHASER_VERSION='"$(VERSION)"'
LDLIBS  := $(PKG_LIBS) -lpthread -lm -lresolv

ROLES := simplex duplex receiver transmitter sdrreceiver
BINS  := $(addprefix tailchaser-,$(ROLES)) tailchaser-setup

SRC := src/main.c src/role.c src/config.c src/engine.c src/audio.c src/audioproc.c src/ctcss.c src/cw.c \
       src/gate.c src/vad.c src/dtmf.c \
       src/reflector.c src/refmsg.c src/refcrypto.c src/tls.c src/pki.c src/srv.c \
       src/jitter.c src/opus_codec.c \
       src/nettrx.c src/netrx.c src/sdr.c src/monitor.c \
       src/status.c src/admin.c src/system.c src/level.c src/sa818.c src/serial_worker.c src/mixer.c \
       src/detect.c src/log.c src/util.c src/wav.c src/subaudio.c src/advice.c
GPIOD_MAJOR := $(firstword $(subst ., ,$(shell pkg-config --modversion libgpiod 2>/dev/null)))
ifdef NOGPIO
SRC += src/gpio_stub.c
else ifeq ($(GPIOD_MAJOR),1)
SRC += src/gpio_v1.c
else
SRC += src/gpio.c
endif
OBJ := $(SRC:.c=.o)
DEP := $(OBJ:.o=.d) $(patsubst %,src/bin/%.d,$(ROLES) setup)

TOOL_CFLAGS := $(CSTD) $(WARN) $(OPT) -D_GNU_SOURCE -Isrc
TOOLS := vadtest gatetest dtmftest agctest ctcsstest opuspkt iqgen subaudiotest mixertest

PREFIX  ?= /usr/local
DESTDIR ?=
ROLE    ?=
INSTALL_ROLES := $(if $(ROLE),$(ROLE),$(ROLES))

.PHONY: all debug clean install install-system uninstall pkgcheck tools check interop cutover systemtest image

all: pkgcheck $(BINS)

debug: OPT := -Og -g -fsanitize=address,undefined
debug: clean $(BINS)

# The five programs are the same objects behind five one-line main()s.
tailchaser-%: src/bin/%.o $(OBJ)
	$(CC) $(CFLAGS) $< $(OBJ) -o $@ $(LDLIBS)

# keep the objects when only one program is built (make tailchaser-receiver)
.SECONDARY: $(OBJ) $(patsubst %,src/bin/%.o,$(ROLES) setup)

src/%.o: src/%.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# The admin page is a file of its own; it is compiled in as an array.
src/admin_page.h: src/admin.html
	{ echo 'static const unsigned char ADMIN_PAGE[] = {'; \
	  od -An -v -tx1 $< | sed 's/ \([0-9a-f][0-9a-f]\)/0x\1,/g'; echo '};'; } > $@
src/admin.o: src/admin_page.h

-include $(DEP)

tools: $(TOOLS)

vadtest: tools/vadtest.c src/vad.c src/wav.c
	$(CC) $(TOOL_CFLAGS) $^ -o $@ -lm

dtmftest: tools/dtmftest.c src/dtmf.c src/wav.c
	$(CC) $(TOOL_CFLAGS) $^ -o $@ -lm

gatetest: tools/gatetest.c src/gate.c src/vad.c src/dtmf.c src/wav.c
	$(CC) $(TOOL_CFLAGS) $^ -o $@ -lm

agctest: tools/agctest.c src/audioproc.c src/wav.c
	$(CC) $(TOOL_CFLAGS) $^ -o $@ -lm

mixertest: tools/mixertest.c src/mixer.c src/log.c
	$(CC) $(TOOL_CFLAGS) $(PKG_CFLAGS) $^ -o $@ -lasound -lm

subaudiotest: tools/subaudiotest.c src/subaudio.c src/wav.c
	$(CC) $(TOOL_CFLAGS) $^ -o $@ -lm

iqgen: tools/iqgen.c
	$(CC) $(CFLAGS) -o $@ $< -lm

opuspkt: tools/opuspkt.c
	$(CC) $(TOOL_CFLAGS) $(PKG_CFLAGS) $^ -o $@ -lopus

ctcsstest: tools/ctcsstest.c src/ctcss.c src/audioproc.c src/wav.c
	$(CC) $(TOOL_CFLAGS) $^ -o $@ -lm

# Without hardware: the programs play generated WAV files as squelch openings
# and record what they would transmit, while stand-ins take the part of the
# reflector, the repeater and the SA818.
check: $(BINS) dtmftest gatetest agctest ctcsstest opuspkt iqgen subaudiotest
	sh tests/migrate.sh ./tailchaser-simplex
	sh tests/soundcard.sh
	python3 tests/subaudio.py ./subaudiotest ./tailchaser-duplex ./tailchaser-simplex
	python3 tests/subaudio_input.py ./subaudiotest ./tailchaser-duplex ./tailchaser-simplex ./tailchaser-receiver ./tailchaser-transmitter
	python3 tests/advice.py ./subaudiotest ./tailchaser-duplex ./tailchaser-receiver ./tailchaser-transmitter
	python3 tests/band.py ./tailchaser-duplex
	python3 tests/parrot.py ./tailchaser-simplex
	python3 tests/dtmf.py ./dtmftest ./gatetest
	python3 tests/agc.py ./agctest
	python3 tests/ctcss.py ./ctcsstest ./tailchaser-receiver
	python3 tests/announce.py ./tailchaser-duplex tools/tailchaser-announce
	python3 tools/devcal.py --selftest
	python3 tools/sdrlag.py --selftest
	python3 tests/admin.py ./tailchaser-duplex
	python3 tests/levels.py ./tailchaser-duplex
	python3 tests/setup.py ./tailchaser-setup ./tailchaser-duplex tools/tailchaser-helper
	python3 tests/monitor.py ./tailchaser-duplex
	python3 tests/sdr.py ./tailchaser-sdrreceiver ./opuspkt
	python3 tests/usbsdr.py ./tailchaser-receiver ./iqgen
	python3 tests/voter.py ./tailchaser-receiver ./tailchaser-duplex ./tailchaser-simplex
	python3 tests/multirx.py ./tailchaser-receiver ./tailchaser-duplex ./tailchaser-transmitter ./tailchaser-sdrreceiver
	python3 tests/e2e_receiver.py ./tailchaser-receiver
	python3 tests/e2e_repeater.py ./tailchaser-receiver ./tailchaser-transmitter ./tailchaser-duplex
	python3 tests/e2e_simplex.py ./tailchaser-simplex

# Not part of `make check`: these need Docker.
interop: tailchaser-simplex
	python3 tests/interop.py ./tailchaser-simplex $(REFLECTOR_IMAGE)

cutover:
	sh tests/cutover.sh

systemtest:
	sh tests/system.sh

# The SD card image (README, "The ready-made image"). Needs root.
image:
	image/build.sh

pkgcheck:
	@pkg-config --exists $(PKGS) || { \
	  echo "ERROR: missing dev packages. Install: libasound2-dev libopus-dev libgpiod-dev libssl-dev"; \
	  echo "       (no libgpiod on this machine? build with: make NOGPIO=1)"; \
	  exit 1; }
	@echo "libgpiod: $$(pkg-config --modversion libgpiod 2>/dev/null || echo none) -> $(filter src/gpio%,$(SRC))"

clean:
	$(RM) src/*.o src/*.d src/bin/*.o src/bin/*.d src/admin_page.h $(BINS) $(TOOLS)

install: $(addprefix tailchaser-,$(INSTALL_ROLES))
	@for r in $(INSTALL_ROLES); do \
	  install -Dm755 tailchaser-$$r $(DESTDIR)$(PREFIX)/sbin/tailchaser-$$r && \
	  install -Dm644 systemd/tailchaser-$$r.service $(DESTDIR)/etc/systemd/system/tailchaser-$$r.service && \
	  install -Dm644 config/$$r.conf.example $(DESTDIR)/etc/tailchaser/$$r.conf.example && \
	  echo "installed tailchaser-$$r"; \
	done
	@install -Dm755 tools/tailchaser-announce $(DESTDIR)$(PREFIX)/bin/tailchaser-announce
	@install -Dm755 tools/tailchaser-soundcard $(DESTDIR)$(PREFIX)/sbin/tailchaser-soundcard
	@install -Dm644 systemd/tailchaser-soundcard.service $(DESTDIR)/etc/systemd/system/tailchaser-soundcard.service
	@install -Dm644 systemd/tailchaser-announce@.service $(DESTDIR)/etc/systemd/system/tailchaser-announce@.service
	@install -Dm644 systemd/tailchaser-announce@.timer $(DESTDIR)/etc/systemd/system/tailchaser-announce@.timer

# The overlay for the TI TLV320AIC3204 audio module (system/overlays): next to
# the firmware's own, where a Pi keeps them. Skipped where there is no such
# directory (not a Pi) or no dtc.
OVERLAY_DIR ?= $(firstword $(wildcard $(DESTDIR)/boot/firmware/overlays $(DESTDIR)/boot/overlays))
install-overlay:
	@if [ -z "$(OVERLAY_DIR)" ]; then echo "no overlays directory (not a Pi): the TLV320 overlay is not installed"; \
	elif ! command -v dtc >/dev/null 2>&1; then echo "no dtc (apt install device-tree-compiler): the TLV320 overlay is not installed"; \
	else dtc -@ -I dts -O dtb -o $(OVERLAY_DIR)/tailchaser-audiosense.dtbo system/overlays/tailchaser-audiosense.dts && \
	     echo "installed $(OVERLAY_DIR)/tailchaser-audiosense.dtbo"; fi

# What makes a box look after itself from the admin pages: the root helper
# and the one sudo rule for it, the setup pages, and the check that brings them
# back when a setup does not work. The five units may then run sudo (a drop-in;
# the rest of their sandbox stays). Nothing is enabled or started here.
LIBDIR   := $(DESTDIR)$(PREFIX)/lib/tailchaser
SSH_USER ?= $(SUDO_USER)
install-system: tailchaser-setup
	install -Dm755 tailchaser-setup $(DESTDIR)$(PREFIX)/sbin/tailchaser-setup
	install -Dm755 tools/tailchaser-helper $(LIBDIR)/tailchaser-helper
	install -Dm644 systemd/tailchaser-setup.service $(DESTDIR)/etc/systemd/system/tailchaser-setup.service
	install -Dm644 systemd/tailchaser-setup-check.service $(DESTDIR)/etc/systemd/system/tailchaser-setup-check.service
	@for r in $(ROLES); do \
	  install -Dm644 systemd/system-admin.conf $(DESTDIR)/etc/systemd/system/tailchaser-$$r.service.d/10-system-admin.conf || exit 1; \
	done
	install -Dm440 system/sudoers $(DESTDIR)/etc/sudoers.d/tailchaser
	@$(MAKE) --no-print-directory install-overlay
	@if [ -z "$(DESTDIR)" ] && command -v visudo >/dev/null 2>&1; then visudo -cf /etc/sudoers.d/tailchaser >/dev/null || \
	  { rm -f /etc/sudoers.d/tailchaser; echo "ERROR: the sudo rule was refused by visudo, and removed again"; exit 1; }; fi
	@install -d -m755 $(DESTDIR)/etc/tailchaser
	@if [ ! -f $(DESTDIR)/etc/tailchaser/system.conf ]; then \
	  { echo "# TailChaser: the box itself. Read by tailchaser-helper, as root."; \
	    echo "# The user whose SSH keys the admin pages list, add and remove:"; \
	    echo "SSH_USER=$(SSH_USER)"; } > $(DESTDIR)/etc/tailchaser/system.conf; \
	  chmod 644 $(DESTDIR)/etc/tailchaser/system.conf; \
	  echo "SSH keys from the admin pages are for the user '$(SSH_USER)' (/etc/tailchaser/system.conf)"; fi
	@echo "installed: tailchaser-setup, tailchaser-helper and its sudo rule — restart the program to see it in /admin"

uninstall:
	@for r in $(INSTALL_ROLES); do \
	  $(RM) $(DESTDIR)$(PREFIX)/sbin/tailchaser-$$r $(DESTDIR)/etc/systemd/system/tailchaser-$$r.service; \
	done
