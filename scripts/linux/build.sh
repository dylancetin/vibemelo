#!/bin/bash
# Build VibeMelo for Linux inside the podman image (no compiler needed on the host).
#   scripts/linux/build.sh [--target <name>]... [-k] [--reconfigure] [--clean] [-DVAR=VALUE]...
# No --target = everything (VST3, Standalone, CLI, all tests).
# Env: VIBEMELO_BUILD_DIR (default <repo>/build-linux), VIBEMELO_JOBS (default 10),
#      VIBEMELO_BUILD_TYPE (default RelWithDebInfo), VIBEMELO_HOME (default ~/.cache/vibemelo).
# Builds on this machine are serialised with a lock; a second build waits for the first.
set -euo pipefail
source "$(dirname "$(readlink -f "$0")")/common.sh"
JOBS="${VIBEMELO_JOBS:-10}"; BUILD_TYPE="${VIBEMELO_BUILD_TYPE:-RelWithDebInfo}"
TARGETS=(); RECONF=0; KEEP=""; CMAKE_ARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --target) TARGETS+=("$2"); shift ;;
        --reconfigure) RECONF=1 ;;
        --clean) rm -rf "${BUILD}"; mkdir -p "${BUILD}" ;;
        --keep-going|-k) KEEP="-k 0" ;;
        -D*) CMAKE_ARGS+=("$1"); RECONF=1 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
    shift
done
INNER=$(cat <<'INNER_EOF'
set -euo pipefail
if [ ! -f "$BUILD/build.ninja" ] || [ "$RECONF" = 1 ]; then
    cmake -S "$SRC" -B "$BUILD" -G Ninja \
        -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
        -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-O2 -g1 -DNDEBUG" -DCMAKE_C_FLAGS_RELWITHDEBINFO="-O2 -g1 -DNDEBUG" \
        -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
        -DVIBEMELO_JUCE_DIR="$TOOL/JUCE" $CMAKE_ARGS
fi
ccache -M 20G >/dev/null
# shellcheck disable=SC2086
if [ -n "$TARGETS" ]; then cmake --build "$BUILD" -j "$JOBS" --target $TARGETS -- $KEEP
else cmake --build "$BUILD" -j "$JOBS" -- $KEEP; fi
INNER_EOF
)
echo "[build.sh] waiting for build lock ..." >&2
exec 9>"${TOOL}/build.lock"; flock 9
echo "[build.sh] building ${SRC} -> ${BUILD} (targets=${TARGETS[*]:-all}, -j${JOBS})" >&2
in_container -e RECONF="${RECONF}" -e JOBS="${JOBS}" -e BUILD_TYPE="${BUILD_TYPE}" \
    -e TARGETS="${TARGETS[*]:-}" -e CMAKE_ARGS="${CMAKE_ARGS[*]:-}" -e KEEP="${KEEP}" \
    "${IMAGE}" bash -c "${INNER}"
