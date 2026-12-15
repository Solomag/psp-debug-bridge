#!/usr/bin/env bash
# Test EBOOT for the shared network (brings Wi-Fi up and down 3 times):  PSPDEV=/path/to/pspdev ./build.sh [clean]
set -euo pipefail
: "${PSPDEV:?set PSPDEV to the pspdev toolchain folder}"
export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")"
make ${1:-}
