#!/bin/bash
# Run the unit tests of a finished build (ctest) under Xvfb.
#   scripts/linux/test.sh [ctest args]      default: --output-on-failure -j4
set -euo pipefail
source "$(dirname "$(readlink -f "$0")")/common.sh"
[ $# -gt 0 ] || set -- --output-on-failure -j4
in_container "${IMAGE}" xvfb-run -a -s "-screen 0 1600x1000x24 -noreset" \
    bash -c 'python3 -I "$SRC/scripts/linux/xvfb-intern-atoms.py"; cd "$BUILD" && ctest "$@"' ctest "$@"
