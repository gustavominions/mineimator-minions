#!/usr/bin/env bash
set -euo pipefail
phase=core
case "$QA_SCOPE" in full|project-io|render-export|production|smoke) ;; *) exit 1;; esac
printf 'native QA scope: %s revision: %s phase: %s\n' "$QA_SCOPE" "$GITHUB_SHA" "$phase"
if [ "$phase" = core ]; then
  printf '## native QA\n\n- scope: %s\n- revision: %s\n' "$QA_SCOPE" "$GITHUB_SHA" >> "$GITHUB_STEP_SUMMARY"
fi
smoke="$RUNNER_TEMP/editor-smoke"
run="$smoke"
if [ "$phase" != core ]; then run="$smoke/$phase"; fi
mkdir -p "$run"/{home,config,cache,data,runtime}
chmod 700 "$run/runtime"
export HOME="$run/home" XDG_CONFIG_HOME="$run/config"
export XDG_CACHE_HOME="$run/cache" XDG_DATA_HOME="$run/data"
export XDG_RUNTIME_DIR="$run/runtime" QT_QPA_PLATFORM=xcb
export LIBGL_ALWAYS_SOFTWARE=1 ALSOFT_DRIVERS=null
unset MINEIMATOR_MCP_TOKEN MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS MINEIMATOR_WORLD_ATLAS_TEST
if [ "$ASSET_TESTS" = true ]; then
  export QT_HASH_SEED=0 MINEIMATOR_ANIMATION_LAYERS_QA=1 MINEIMATOR_POSE_LIBRARY_QA=1 QT_SCALE_FACTOR=1 QT_AUTO_SCREEN_SCALE_FACTOR=0
  
fi
if [ "$NATIVE_ATLAS_OPTIN" = true ]; then
  test "$QA_SCOPE" = full && test "$RENDER_TESTS" = true && test "$RENDER_BENCH" = true
  export MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS=1
  mkdir -p "$HOME/Mine-imator"
  printf '%s\n' '{"format":29,"interface":{"view_second_show":true,"view_second_gizmos":true}}' > "$HOME/Mine-imator/settings.midata"
fi
export MINEIMATOR_BLOCK_RESTORE_FLAG="$smoke/block-restore.flag"
rm -f "$MINEIMATOR_BLOCK_RESTORE_FLAG"
port=47321
display_args="-screen 0 1280x720x24 -nolisten tcp +extension GLX"
xvfb-run -a -e "$run/xvfb-glx.log" -s "$display_args" glxinfo -B
cd "$GITHUB_WORKSPACE/build-editor"
app="$PWD/Mine-imator"
xvfb-run -a -e "$run/xvfb.log" -s "$display_args" sh -c 'echo $$ > "$1"; printf "%s\n%s\n" "$DISPLAY" "$XAUTHORITY" > "$2"; shift 2; exec "$@"' \
  sh "$run/editor.pid" "$run/display.env" "$app" --gfx gl --mcp-port "$port" > "$run/editor.log" 2>&1 &
wrapper=$!
cleanup() {
  if kill -0 "$wrapper" 2>/dev/null; then
    if [ -f "$run/editor.pid" ]; then
      kill "$(cat "$run/editor.pid")" 2>/dev/null || true
    else
      kill "$wrapper" 2>/dev/null || true
    fi
  fi
  wait "$wrapper" 2>/dev/null || true
}
trap cleanup EXIT
ready=0
seen_live=0
started=$SECONDS
limit=120
if [ "$ASSET_TESTS" = true ]; then limit=240; fi
while ((SECONDS - started < limit)); do
  if ! kill -0 "$wrapper" 2>/dev/null; then
    tail -120 "$run/editor.log"
    exit 1
  fi
  if curl --noproxy '*' -fs --max-time 2 "http://127.0.0.1:$port/health" -o "$run/health.json"; then
    if state=$(python3 - "$run/health.json" "$port" <<'PY'
import json
import sys
with open(sys.argv[1]) as f:
    health = json.load(f)
live = health.get("ok") is True and health.get("app") == "Mine-imator"
live = live and health.get("port") == int(sys.argv[2])
if not live:
    sys.exit(1)
ready = health.get("assets_ready") is True and health.get("window_state") == ""
print("ready" if ready else "live")
PY
    ); then
      if [ "$seen_live" = 0 ]; then
        printf 'editor liveness after %ss: ' "$((SECONDS - started))"
        cat "$run/health.json"
        printf '\n'
        seen_live=1
      fi
      if [ "$state" = ready ]; then
        printf 'editor scene ready after %ss: ' "$((SECONDS - started))"
        cat "$run/health.json"
        printf '\n'
        ready=1
        break
      fi
    fi
  fi
  sleep 1
done
if [ "$ready" != 1 ]; then
  echo "editor scene readiness timed out after ${limit}s" >&2
  tail -120 "$run/editor.log"
  exit 1
fi
"$RUNNER_TEMP/editor-venv/bin/python" - "$port" <<'PY'
import sys
import anyio
import httpx
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client

async def ping():
    url = f"http://127.0.0.1:{sys.argv[1]}/mcp"
    async with httpx.AsyncClient(trust_env=False) as http:
        async with streamable_http_client(url, http_client=http) as (read, write, _):
            async with ClientSession(read, write) as session:
                info = await session.initialize()
                assert info.protocolVersion == "2025-03-26", info
                await session.send_ping()

anyio.run(ping)
PY
grep -F 'uni.name == QLatin1String("uBlockColors");' "$GITHUB_WORKSPACE/CppProject/Asset/Shader.cpp"
grep -F 'submit(static_cast<const VarType&>(arrOrMatrix).Arr(), std::true_type{});' "$GITHUB_WORKSPACE/CppProject/Asset/Shader.cpp"
if grep -E 'PaletteStage|PALETTE_ABBA|MINEIMATOR_PALETTE_BORROW_FLAG' "$GITHUB_WORKSPACE/CppProject/Asset/Shader.cpp"; then exit 1; fi
python3 "$GITHUB_WORKSPACE/tests/native_block_restore_abba.py" --disposable-editor "$port" --flag "$MINEIMATOR_BLOCK_RESTORE_FLAG" --editor-log "$smoke/editor.log" --reference "$GITHUB_WORKSPACE/tests/block_restore_prior_reference.json" | tee "$smoke/block-restore-abba.log"
grep -F 'native combined palette and block restore exact prior PNG ABBA passed' "$smoke/block-restore-abba.log"
grep -F 'BLOCK_RESTORE_ABBA 0' "$smoke/editor.log"
grep -F 'BLOCK_RESTORE_ABBA 1' "$smoke/editor.log"
cleanup
trap - EXIT
