#!/bin/bash
# Run a command (default: a shell) in the build container with the repo mounted at the same path.
#   scripts/linux/run.sh [cmd...]
# Mount extra host folders read-only with VIBEMELO_MOUNTS=/path/a:/path/b
set -euo pipefail
source "$(dirname "$(readlink -f "$0")")/common.sh"
[ $# -gt 0 ] || set -- bash
in_container "${IMAGE}" "$@"
