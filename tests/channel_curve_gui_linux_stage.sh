#!/usr/bin/env bash
set -euo pipefail
app="$1"
out="$2"
port=47427
mkdir -p "$out"/{home,config,cache,data,runtime,tmp}
chmod 700 "$out/runtime"
export HOME="$out/home" XDG_CONFIG_HOME="$out/config" XDG_CACHE_HOME="$out/cache"
export XDG_DATA_HOME="$out/data" XDG_RUNTIME_DIR="$out/runtime" TMPDIR="$out/tmp"
export QT_QPA_PLATFORM=xcb QT_SCALE_FACTOR=1 QT_AUTO_SCREEN_SCALE_FACTOR=0
export LIBGL_ALWAYS_SOFTWARE=1 ALSOFT_DRIVERS=null MINEIMATOR_CURVE_CARDS_QA=1
export MINEIMATOR_CURVE_CAPTURE_DIR="$out"
unset MINEIMATOR_MCP_TOKEN MINEIMATOR_WORLD_ATLAS_TEST MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS
"$app" --gfx gl --mcp-port "$port" > "$out/editor.log" 2>&1 &
pid=$!
cleanup() {
  if kill -0 "$pid" 2>/dev/null; then
    kill -TERM "$pid" 2>/dev/null || true
    for ((i=0; i<20; ++i)); do
      kill -0 "$pid" 2>/dev/null || break
      sleep .25
    done
    if kill -0 "$pid" 2>/dev/null; then kill -KILL "$pid" 2>/dev/null || true; fi
  fi
  wait "$pid" 2>/dev/null || true
}
trap 'rc=$?; cleanup; if ((rc)); then tail -100 "$out/editor.log"; fi; exit "$rc"' EXIT
trap 'exit 143' TERM
ready=0
started=$SECONDS
while ((SECONDS - started < 240)); do
  kill -0 "$pid" 2>/dev/null || exit 1
  if curl --noproxy '*' -fs --max-time 2 "http://127.0.0.1:$port/health" -o "$out/health.json" &&
    python3 -c 'import json,sys; h=json.load(open(sys.argv[1])); sys.exit(not (h.get("ok") is True and h.get("app") == "Mine-imator" and h.get("port") == int(sys.argv[2]) and h.get("assets_ready") is True and h.get("window_state") == ""))' "$out/health.json" "$port"; then
    ready=1
    break
  fi
  sleep 1
done
test "$ready" = 1
printf 'curve workspace native ready after %ss\n' "$((SECONDS - started))"
timeout -k 5s 120s python3 "$GITHUB_WORKSPACE/tests/mcp_channel_curve_gui_linux_stage.py" \
  --disposable-editor "$port" --trace "$out/editor.log" --screenshot "$out/curve-workspace.png"
test -s "$out/curve-workspace.png"
test -s "$out/curve-workspace-edited.png"
