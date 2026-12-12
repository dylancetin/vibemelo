# Shared by build.sh / run.sh / test.sh / shot.sh. Sourced, not executed.
# State shared by every checkout and worktree lives in VIBEMELO_HOME (JUCE clone, ccache, build lock).
SCRIPTS="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
SRC="$(cd "${SCRIPTS}/../.." && pwd)"
TOOL="${VIBEMELO_HOME:-${XDG_CACHE_HOME:-${HOME}/.cache}/vibemelo}"
IMAGE="${VIBEMELO_IMAGE:-localhost/vibemelo-build:latest}"
BUILD="${VIBEMELO_BUILD_DIR:-${SRC}/build-linux}"
case "${BUILD}" in /*) ;; *) BUILD="${SRC}/${BUILD}" ;; esac
mkdir -p "${TOOL}/ccache" "${TOOL}/home" "${BUILD}"

if ! podman image exists "${IMAGE}"; then
    echo "[vibemelo] building ${IMAGE} ..." >&2
    podman build -q -t "${IMAGE}" -f "${SCRIPTS}/Containerfile" "${SCRIPTS}" >&2
fi
if [ ! -f "${TOOL}/JUCE/CMakeLists.txt" ]; then
    echo "[vibemelo] cloning JUCE 8.0.12 into ${TOOL}/JUCE ..." >&2
    git clone --depth 1 --branch 8.0.12 https://github.com/juce-framework/JUCE.git "${TOOL}/JUCE" >&2
fi

MOUNTS=(-v "${SRC}:${SRC}" -v "${TOOL}:${TOOL}")
case "${BUILD}" in "${SRC}"/*) ;; *) MOUNTS+=(-v "${BUILD}:${BUILD}") ;; esac
# Worktrees keep their git metadata in the main repo's .git; mount it read-only.
if [ -f "${SRC}/.git" ]; then
    common="$(git -C "${SRC}" rev-parse --git-common-dir 2>/dev/null || true)"
    [ -n "${common}" ] && common="$(cd "${SRC}" && cd "${common}" && pwd)" && MOUNTS+=(-v "${common}:${common}:ro")
fi
# Extra read-only mounts, colon separated (e.g. a folder of test audio).
IFS=':' read -ra _extra <<< "${VIBEMELO_MOUNTS:-}"
for m in "${_extra[@]}"; do [ -n "$m" ] && MOUNTS+=(-v "${m}:${m}:ro"); done

in_container() {
    local tty=(); [ -t 0 ] && [ -t 1 ] && tty=(-it)
    podman run --rm --init "${tty[@]}" --userns=keep-id --security-opt label=disable \
        "${MOUNTS[@]}" -w "${SRC}" \
        -e HOME="${TOOL}/home" -e CCACHE_DIR="${TOOL}/ccache" -e CCACHE_BASEDIR="${SRC}" \
        -e SRC="${SRC}" -e BUILD="${BUILD}" -e TOOL="${TOOL}" "$@"
}
