#!/usr/bin/env bash
# Test EBOOT with a known hot function, for `pspdb profile`:  PSPDEV=/path/to/pspdev ./build.sh [clean]
set -euo pipefail
: "${PSPDEV:?set PSPDEV to the pspdev toolchain folder}"
export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")"
make ${1:-}
