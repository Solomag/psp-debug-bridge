#!/usr/bin/env bash
# Build both PRX with PSPDEV (https://pspdev.github.io). Output: dist/SEPLUGINS/RemoteControl/
#   PSPDEV=/path/to/pspdev ./build.sh [clean]
# From Windows via WSL:  wsl -- bash ./build.sh
set -euo pipefail
: "${PSPDEV:?set PSPDEV to the pspdev toolchain folder}"
export PATH="$PSPDEV/bin:$PATH"
ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT/plugin/kernel"
make ${1:-}
# stubs for the user module to call the kernel library by syscall
psp-build-exports -s exports.exp
mv -f RemoteCtrlLib.S ../net/
cd "$ROOT/plugin/net"
make ${1:-}
if [ -z "${1:-}" ]; then
    OUT="$ROOT/dist/SEPLUGINS/RemoteControl"
    mkdir -p "$OUT"
    cp "$ROOT/plugin/kernel/remotectrl.prx" "$ROOT/plugin/net/remotectrl_net.prx" "$ROOT/plugin/remotectrl.ini" "$OUT/"
    ls -la "$OUT"
fi
