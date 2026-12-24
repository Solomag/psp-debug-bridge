#!/usr/bin/env bash
# The release zip from what ./build.sh made: dist/pspdb-<version>.zip with
# SEPLUGINS/pspdb/ (both PRX and the ini), PSP/GAME/pspdb_setup/ (the setup EBOOT), pc/ (the PC tool), README.md, README.ru.md,
# SECURITY.md, LICENSE and THIRD-PARTY-NOTICES.txt.
#   ./build.sh && tools/package.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
VER="$(sed -n 's/^#define RC_VERSION *"\([^"]*\)".*/\1/p' plugin/common/rc_protocol.h)"
[ -n "$VER" ] || { echo "no RC_VERSION in plugin/common/rc_protocol.h" >&2; exit 1; }
PCVER="$(sed -n 's/^PC_VERSION *= *"\([^"]*\)".*/\1/p' pc/pspdb.py)"
[ "$PCVER" = "$VER" ] || { echo "pc/pspdb.py PC_VERSION ($PCVER) differs from RC_VERSION ($VER)" >&2; exit 1; }
FILES=(SEPLUGINS/pspdb/pspdb.prx SEPLUGINS/pspdb/pspdb_net.prx SEPLUGINS/pspdb/pspdb.ini PSP/GAME/pspdb_setup/EBOOT.PBP)
for f in "${FILES[@]}"; do
    [ -f "dist/$f" ] || { echo "dist/$f is missing: run ./build.sh first" >&2; exit 1; }
done
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/SEPLUGINS/pspdb"
for f in "${FILES[@]}"; do mkdir -p "$STAGE/$(dirname "$f")"; cp "dist/$f" "$STAGE/$f"; done
cp plugin/ICON0.PNG "$STAGE/SEPLUGINS/pspdb/ICON0.PNG"
cp README.md README.ru.md SECURITY.md LICENSE THIRD-PARTY-NOTICES.txt "$STAGE/"
mkdir -p "$STAGE/pc"
cp pc/pspdb.py pc/pspsym.py pc/psptest.py pc/pspscan.py pc/pspprof.py pc/pspmacro.py pc/pspvideo.py pc/pspfiles.py pc/pspsaves.py pc/pspplugins.py pc/pspdb pc/pspdb.cmd "$STAGE/pc/"
printf 'pyusb\nlibusb-package\n' > "$STAGE/pc/requirements.txt"
ZIP="$ROOT/dist/pspdb-$VER.zip"
rm -f "$ZIP"
cd "$STAGE"
if command -v zip >/dev/null; then
    zip -q -X -r "$ZIP" SEPLUGINS PSP pc README.md README.ru.md SECURITY.md LICENSE THIRD-PARTY-NOTICES.txt
else
    python3 -m zipfile -c "$ZIP" SEPLUGINS PSP pc README.md README.ru.md SECURITY.md LICENSE THIRD-PARTY-NOTICES.txt
fi
echo "$ZIP"
