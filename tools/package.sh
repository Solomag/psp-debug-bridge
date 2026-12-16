#!/usr/bin/env bash
# The release zip from what ./build.sh made: dist/pspdb-<version>.zip with
# SEPLUGINS/pspdb/ (both PRX and the ini), README.md, README.ru.md and LICENSE.
#   ./build.sh && tools/package.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
VER="$(sed -n 's/^#define RC_VERSION *"\([^"]*\)".*/\1/p' plugin/common/rc_protocol.h)"
[ -n "$VER" ] || { echo "no RC_VERSION in plugin/common/rc_protocol.h" >&2; exit 1; }
FILES=(SEPLUGINS/pspdb/pspdb.prx SEPLUGINS/pspdb/pspdb_net.prx SEPLUGINS/pspdb/pspdb.ini)
for f in "${FILES[@]}"; do
    [ -f "dist/$f" ] || { echo "dist/$f is missing: run ./build.sh first" >&2; exit 1; }
done
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/SEPLUGINS/pspdb"
cp "${FILES[@]/#/dist/}" "$STAGE/SEPLUGINS/pspdb/"
cp README.md README.ru.md LICENSE "$STAGE/"
ZIP="$ROOT/dist/pspdb-$VER.zip"
rm -f "$ZIP"
cd "$STAGE"
if command -v zip >/dev/null; then
    zip -q -X -r "$ZIP" SEPLUGINS README.md README.ru.md LICENSE
else
    python3 -m zipfile -c "$ZIP" SEPLUGINS README.md README.ru.md LICENSE
fi
echo "$ZIP"
