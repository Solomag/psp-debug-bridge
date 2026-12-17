#!/usr/bin/env bash
# The setup EBOOT:  PSPDEV=/path/to/pspdev ./build.sh [clean]   (build.sh in the repository root calls this)
set -euo pipefail
: "${PSPDEV:?set PSPDEV to the pspdev toolchain folder}"
export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")"
make ${1:-}
