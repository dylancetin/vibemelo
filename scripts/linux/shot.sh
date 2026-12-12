#!/bin/bash
# Launch the Standalone headlessly (Xvfb, no window manager), optionally drive it, and save a screenshot.
#   scripts/linux/shot.sh <out.png> [--size WxH] [--wait SECONDS] [--script FILE] [-- app args...]
# --script FILE: bash snippet run inside the container once the app is up, before the screenshot.
#   It can use xdotool (mousemove/click/key/type), sleep, and `import -window root extra.png`.
#   $APP_PID is the app's pid. The app window is placed at 0,0 and fills the screen.
# Env VIBEMELO_OPEN=<audio or .vibemelo file> makes the app load that file at startup (path must be inside the repo
# or ~/.cache/vibemelo, or mounted with VIBEMELO_MOUNTS). VIBEMELO_WINDOW_SIZE is set to --size for the app.
# App stdout/stderr go to <out.png>.log
set -euo pipefail
source "$(dirname "$(readlink -f "$0")")/common.sh"
OUT="$(realpath -m "${1:?usage: shot.sh <out.png> [--size WxH] [--wait S] [--script FILE] [-- app args]}")"; shift
SIZE=1600x1000; WAIT=4; SCRIPT=""
while [ $# -gt 0 ]; do
    case "$1" in
        --size) SIZE="$2"; shift ;;
        --wait) WAIT="$2"; shift ;;
        --script) SCRIPT="$(readlink -f "$2")"; shift ;;
        --) shift; break ;;
        *) break ;;
    esac
    shift
done
APP="$(find "${BUILD}" -type f -path '*Standalone/VibeMelo' | head -1)"
[ -n "${APP}" ] || { echo "Standalone not built; run scripts/linux/build.sh --target VibeMelo_Standalone" >&2; exit 1; }
mkdir -p "$(dirname "${OUT}")"
case "${OUT}" in "${SRC}"/*|"${TOOL}"/*) ;; *) MOUNTS+=(-v "$(dirname "${OUT}"):$(dirname "${OUT}")") ;; esac
[ -z "${SCRIPT}" ] || MOUNTS+=(-v "${SCRIPT}:${SCRIPT}:ro")
in_container -e APP="${APP}" -e OUT="${OUT}" -e WAIT="${WAIT}" -e SCRIPT="${SCRIPT}" -e VIBEMELO_WINDOW_SIZE="${SIZE}" -e VIBEMELO_OPEN \
    "${IMAGE}" xvfb-run -a -s "-screen 0 ${SIZE}x24 -noreset" bash -c '
  python3 -I "$SRC/scripts/linux/xvfb-intern-atoms.py"
  "$APP" "$@" > "$OUT.log" 2>&1 & APP_PID=$!; export APP_PID
  sleep "$WAIT"
  if [ -n "$SCRIPT" ]; then cd "$(dirname "$OUT")"; source "$SCRIPT"; fi
  import -window root "$OUT"
  if kill -0 $APP_PID 2>/dev/null; then kill $APP_PID; wait $APP_PID 2>/dev/null || true; echo "[shot.sh] app alive, screenshot: $OUT"
  else wait $APP_PID; echo "[shot.sh] APP DIED rc=$? (see $OUT.log)"; exit 1; fi
' shot "$@"
