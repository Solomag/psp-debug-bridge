#!/usr/bin/env bash
# Rebuild tests/data/frames.elf (needs PSPDEV):  bash tests/data/build-frames.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
T="$(mktemp -d)"
cp "$HERE/frames.c" "$T/"
cp "$HERE/../../tools/testprx/exports.exp" "$T/"
cat > "$T/Makefile" <<'M'
TARGET = frames
OBJS = frames.o
BUILD_PRX = 1
PRX_EXPORTS = exports.exp
CFLAGS = -g -O1 -G0 -Wall -fno-builtin
CFLAGS += -fdebug-prefix-map=$(CURDIR)=.
LDFLAGS = -nostartfiles -nostdlib
LIBS = -lpspmodinfo -lpspuser -lgcc
PSP_FW_VERSION = 660
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
M
make -C "$T" >/dev/null
cp "$T/frames.elf" "$HERE/"
rm -rf "$T"
