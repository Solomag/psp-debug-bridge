#!/usr/bin/env bash
# Build both PRX with PSPDEV (https://pspdev.github.io). Output: dist/SEPLUGINS/pspdb/
#   PSPDEV=/path/to/pspdev ./build.sh [clean]
# From Windows via WSL:  wsl -- bash ./build.sh
# local/env.sh (not in git), if present, is read first: e.g. PSPDEV=... there.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
[ -f "$ROOT/local/env.sh" ] && . "$ROOT/local/env.sh"
: "${PSPDEV:?set PSPDEV to the pspdev toolchain folder}"
export PATH="$PSPDEV/bin:$PATH"
cd "$ROOT/plugin/kernel"
make ${1:-}
# stubs for the user module to call the kernel library by syscall
psp-build-exports -s exports.exp
mv -f PspdbLib.S ../net/
cd "$ROOT/plugin/net"
make ${1:-}
if [ -z "${1:-}" ]; then
    OUT="$ROOT/dist/SEPLUGINS/pspdb"
    mkdir -p "$OUT"
    cp "$ROOT/plugin/kernel/pspdb.prx" "$ROOT/plugin/net/pspdb_net.prx" "$ROOT/plugin/pspdb.ini" "$OUT/"
    ls -la "$OUT"
    # the setup EBOOT (switches the plugin on in PLUGINS.TXT)
    "$ROOT/tools/installer/build.sh"
    mkdir -p "$ROOT/dist/PSP/GAME/pspdb_setup"
    cp "$ROOT/tools/installer/EBOOT.PBP" "$ROOT/dist/PSP/GAME/pspdb_setup/EBOOT.PBP"
fi
