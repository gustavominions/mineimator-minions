#!/usr/bin/env bash
set -euo pipefail
phase=${1:?native QA phase required}
case "$phase" in core|world|motion|particles|authoring|render|attachments) ;; *) exit 1;; esac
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
unset MINEIMATOR_MCP_TOKEN MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS MINEIMATOR_WORLD_ATLAS_TEST MINEIMATOR_NATIVE_POT_EXPORT_ROOT
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ] && [ "$phase" = world ]; then
  test ! -e "$smoke/pot-export"
  mkdir "$smoke/pot-export"
  export MINEIMATOR_NATIVE_POT_EXPORT_ROOT="$smoke/pot-export"
fi
if [ "$ASSET_TESTS" = true ]; then
  export QT_HASH_SEED=0 MINEIMATOR_ANIMATION_LAYERS_QA=1 MINEIMATOR_POSE_LIBRARY_QA=1 QT_SCALE_FACTOR=1 QT_AUTO_SCREEN_SCALE_FACTOR=0
  if [ "$phase" = core ]; then export MINEIMATOR_WORLD_ATLAS_TEST=1; fi
fi
if [ "$NATIVE_ATLAS_OPTIN" = true ]; then
  test "$QA_SCOPE" = full && test "$RENDER_TESTS" = true && test "$RENDER_BENCH" = true
  export MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS=1
  mkdir -p "$HOME/Mine-imator"
  printf '%s\n' '{"format":29,"interface":{"view_second_show":true,"view_second_gizmos":true}}' > "$HOME/Mine-imator/settings.midata"
fi
unset MINEIMATOR_NATIVE_TRIM_PALETTE_ROOT MINEIMATOR_NATIVE_LEGACY_SKIN_ROOT
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ] && [ "$phase" = world ]; then
  test ! -e "$smoke/trim-palette"
  mkdir "$smoke/trim-palette"
  export MINEIMATOR_NATIVE_TRIM_PALETTE_ROOT="$smoke/trim-palette"
  test ! -e "$smoke/legacy-skin-maps"
  mkdir "$smoke/legacy-skin-maps"
  export MINEIMATOR_NATIVE_LEGACY_SKIN_ROOT="$smoke/legacy-skin-maps"
fi
port=47321
display_args="-screen 0 1280x720x24 -nolisten tcp +extension GLX"
xvfb-run -a -e "$run/xvfb-glx.log" -s "$display_args" glxinfo -B
cd "$GITHUB_WORKSPACE/build-editor"
app="$PWD/Mine-imator"
extra_args=()
if [ "$phase" = attachments ]; then extra_args+=(--verbose-logs); fi
xvfb-run -a -e "$run/xvfb.log" -s "$display_args" sh -c 'echo $$ > "$1"; printf "%s\n%s\n" "$DISPLAY" "$XAUTHORITY" > "$2"; shift 2; exec "$@"' \
  sh "$run/editor.pid" "$run/display.env" "$app" "${extra_args[@]}" --gfx gl --mcp-port "$port" > "$run/editor.log" 2>&1 &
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
  if [ "$phase" = attachments ] && [ -f "$PWD/logs/latest.log" ]; then cp "$PWD/logs/latest.log" "$run/native-diagnostics.log"; fi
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
if [ "$ASSET_TESTS" = true ] && [ "$phase" = core ]; then
  for ((i=0; i<30; ++i)); do
    if grep -q '^WORLD_ATLAS_CACHE ' "$run/editor.log"; then break; fi
    sleep 1
  done
  grep '^WORLD_ATLAS_CACHE 0 ' "$run/editor.log"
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
case "$phase" in
attachments)
python3 "$GITHUB_WORKSPACE/tests/mcp_empty_frame_import.py" --disposable-editor "$port" --output-directory "$run/evidence" | tee "$run/bench.log"
grep -F 'native empty normal/glow frames all six directions, filled/invisible absent, raw NBT, undo redo regeneration and painting exact' "$run/bench.log"
grep -F 'native empty attachment disposable project released before temporary cleanup' "$run/bench.log"
grep -F 'native empty attachment temporary fixture cleanup exact' "$run/bench.log"
grep -F 'skipped filled item frames (unsupported): 1' "$PWD/logs/latest.log"
grep -F 'skipped invisible item frames: 1' "$PWD/logs/latest.log"
;;
core)
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" != project-io ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_render_preset.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_render_capabilities.py" --disposable-editor "$port"
fi
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_timeline_duplicate_history.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_noninteractive_block_create.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_shape_binding_history.py" --disposable-editor "$port" | tee "$smoke/material-map-render.log"
  grep -F 'shape texture, material and normal bindings preserve independent native history, resources, and saved project state' "$smoke/material-map-render.log"
  grep -F 'native SEUS and LabPBR map channel render semantics, history and reopen passed' "$smoke/material-map-render.log"
  python3 - "$port" "$smoke/scene-project" <<'PY'
import json
import sys
from pathlib import Path
from urllib.request import Request, build_opener, ProxyHandler

folder = Path(sys.argv[2]).resolve()
url = f"http://127.0.0.1:{sys.argv[1]}/mcp"
data = json.dumps({
    "jsonrpc": "2.0", "id": 1, "method": "tools/call",
    "params": {"name": "project_action", "arguments": {
        "action": "new", "name": "editor-qa", "folder": str(folder)
    }},
}).encode()
request = Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
with build_opener(ProxyHandler({})).open(request, timeout=30) as reply:
    response = json.load(reply)
assert "error" not in response, response
result = response["result"]
assert not result.get("isError"), result
state = json.loads(result["content"][0]["text"])
assert state["project_name"] == "editor-qa" and Path(state["project_folder"]).resolve() == folder, state
PY
  "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_sdk.py" --port "$port" --executable "$app" --disposable-editor
  python3 "$GITHUB_WORKSPACE/tests/mcp_scene.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_controller.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_reparent.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_rotation_pivot.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_live_look_at.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_copy_rotation_neutral.py" --disposable-editor "$port" --output-directory "$smoke/copy-rotation-neutral" | tee "$smoke/copy-rotation-neutral.log"
  grep -F 'native neutral copy rotation preserves inherited basis and genuine rotation controls' "$smoke/copy-rotation-neutral.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_copy_position_rotation.py" --disposable-editor "$port" --output-directory "$smoke/copy-position-rotation" | tee "$smoke/copy-position-rotation.log"
  grep -F 'native copy position preserves rotation consumers, translation, render and history' "$smoke/copy-position-rotation.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_copy_scale_rotation.py" --disposable-editor "$port" --output-directory "$smoke/copy-scale-rotation" | tee "$smoke/copy-scale-rotation.log"
  grep -F 'native copy scale preserves rotation consumers, actual scale, render and history' "$smoke/copy-scale-rotation.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_copy_rotation_disabled.py" --disposable-editor "$port" --output-directory "$smoke/copy-rotation-disabled" | tee "$smoke/copy-rotation-disabled.log"
  grep -F 'native disabled copy rotation preserves rotation consumers, own geometry, render and history' "$smoke/copy-rotation-disabled.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_look_at_coincident.py" --disposable-editor "$port" --output-directory "$smoke/look-at-coincident" | tee "$smoke/look-at-coincident.log"
  grep -F 'native exact coincident look-at preserves effective authored orientation, crossing, limits, render and history' "$smoke/look-at-coincident.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_ik_controls.py" --disposable-editor "$port" --bend-output "$smoke/bend-ik-continuity" | tee "$smoke/bend-ik-continuity.log"
  grep -F 'native Bend-IK blended authored bend continuity exact' "$smoke/bend-ik-continuity.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_bend_ik_target_scale.py" --disposable-editor "$port" --output-directory "$smoke/bend-ik-target-scale" | tee "$smoke/bend-ik-target-scale.log"
  grep -F 'native Bend-IK target scale preserves rotation-only influence, authored bend, render and history' "$smoke/bend-ik-target-scale.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_bend_ik_owner_scale.py" --disposable-editor "$port" --output-directory "$smoke/bend-ik-owner-scale" | tee "$smoke/bend-ik-owner-scale.log"
  grep -F 'native Bend-IK owner scale preserves orientation-only influence and manual scaled geometry' "$smoke/bend-ik-owner-scale.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_ik_zero_blend.py" --disposable-editor "$port" --output-directory "$smoke/ik-zero-blend" | tee "$smoke/ik-zero-blend.log"
  grep -F 'native zero IK blend preserves authored rotations, bend, animated transitions, render and history' "$smoke/ik-zero-blend.log"
fi
;;
world)
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" != render-export ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_sparse_order.py" --disposable-editor "$port" | tee "$smoke/sparse-order.log"
  grep -F 'native sparse order exact valid workloads passed' "$smoke/sparse-order.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_resource_persistence.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_playback_tempo.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_animation_clip.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_pack_persistence.py" --disposable-editor "$port" --legacy-fixture-directory "$smoke/legacy-pack-fixture"
  python3 "$GITHUB_WORKSPACE/tests/mcp_item_slot_roundtrip.py" --disposable-editor "$port" --output-directory "$smoke/item-slot-roundtrip" | tee "$smoke/item-slot-roundtrip.log"
  grep -F 'native item inventory first match, missing fallback, exact reopen and undo verified' "$smoke/item-slot-roundtrip.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_item_atlas_isolation.py" --disposable-editor "$port" --output-directory "$smoke/item-atlas-isolation" | tee "$smoke/item-atlas-isolation.log"
  grep -F 'native donor and target sprite positive controls passed' "$smoke/item-atlas-isolation.log"
  grep -F 'native non-square item texture does not contaminate unrelated atlas slots' "$smoke/item-atlas-isolation.log"
fi
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_world_export.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_structure_palette.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_decorated_pots.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_authored_pot_export.py" --disposable-editor "$port" --pot-output "$smoke/pot-export"
  python3 "$GITHUB_WORKSPACE/tests/mcp_trim_palette.py" --disposable-editor "$port" --trim-output "$smoke/trim-palette"
  python3 "$GITHUB_WORKSPACE/tests/mcp_legacy_skin_maps.py" --disposable-editor "$port" --output-directory "$smoke/legacy-skin-maps" --expect-trim-collisions | tee "$smoke/legacy-skin-maps.log"
  grep -F 'native legacy standalone and modern PBR skin positive controls exact' "$smoke/legacy-skin-maps.log"
  grep -F 'native legacy pack skin maps preserve exact mirrored limbs and reopen' "$smoke/legacy-skin-maps.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_sign_components.py" --disposable-editor "$port" --translate-fallback
fi
;;
motion)
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_batch_keyframes.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_timeline_markers.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_keyframe_transforms.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_keyframe_curve.py" --disposable-editor "$port" | tee "$smoke/keyframe-curve.log"
  grep -F 'native keyframe retiming, collision checks, exact curves, render and history passed' "$smoke/keyframe-curve.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_camera_lens.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_camera_exposure_roundtrip.py" --disposable-editor "$port" --save-failure-root "$smoke"
  python3 "$GITHUB_WORKSPACE/tests/mcp_composition_guide.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_camera_focus.py" --disposable-editor "$port" --output-directory "$smoke/camera-effect-roundtrip" | tee "$smoke/camera-effect-roundtrip.log"
  grep -F 'native camera effect raw read apply identity, mixed rounding, history, render and persistence exact' "$smoke/camera-effect-roundtrip.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_locked_camera_focus.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_locked_camera_root_focus.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_camera_cut.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_shot_context.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_camera_occlusion_surface.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_planar_mirror_render.py" --disposable-editor "$port" --output-directory "$smoke/planar-mirror-render"
  python3 "$GITHUB_WORKSPACE/tests/mcp_planar_mirror_clip.py" --disposable-editor "$port" --output-directory "$smoke/planar-mirror-clip"
  python3 "$GITHUB_WORKSPACE/tests/mcp_planar_mirror_order.py" --disposable-editor "$port" --output-directory "$smoke/planar-mirror-order"
  python3 "$GITHUB_WORKSPACE/tests/mcp_work_camera_roundtrip.py" --disposable-editor "$port" --output-directory "$smoke/work-camera-roundtrip"
  python3 "$GITHUB_WORKSPACE/tests/mcp_review_shot.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_channel_curves.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_channel_stutter.py" --disposable-editor "$port" --output-directory "$smoke/channel-stutter"
  python3 "$GITHUB_WORKSPACE/tests/mcp_frameskip_bucket.py" --disposable-editor "$port" --output-directory "$smoke/frameskip-bucket"
  python3 "$GITHUB_WORKSPACE/tests/mcp_frameskip_particle.py" --disposable-editor "$port" --output-directory "$smoke/frameskip-particle" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
fi
;;
particles)
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_lifetime.py" --disposable-editor "$port" --output-directory "$smoke/particle-lifetime" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_alpha.py" --disposable-editor "$port" --output-directory "$smoke/particle-alpha" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_cap.py" --disposable-editor "$port" --output-directory "$smoke/particle-cap" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_collision.py" --disposable-editor "$port" --output-directory "$smoke/particle-collision" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_scale.py" --disposable-editor "$port" --output-directory "$smoke/particle-scale" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_animation.py" --disposable-editor "$port" --output-directory "$smoke/particle-animation" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_sheet.py" --disposable-editor "$port" --output-directory "$smoke/particle-sheet" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_still.py" --disposable-editor "$port" --output-directory "$smoke/particle-still" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_bounce.py" --disposable-editor "$port" --output-directory "$smoke/particle-bounce" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_box.py" --disposable-editor "$port" --output-directory "$smoke/particle-box" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_path.py" --disposable-editor "$port" --output-directory "$smoke/particle-path" --preset "$GITHUB_WORKSPACE/Assets/Particles/Weather/Rain.miparticles"
  python3 "$GITHUB_WORKSPACE/tests/mcp_mirror_persistence.py" --disposable-editor "$port" --output-directory "$smoke/mirror-persistence"
  python3 "$GITHUB_WORKSPACE/tests/mcp_pose_recipe.py" --disposable-editor "$port" | tee "$smoke/pose-recipe.log"
  grep -F 'native adaptive pose recipe exact catalog and cycle controls passed' "$smoke/pose-recipe.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_pose.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_pose_mirror.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_retarget_ambiguity.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_grouped_keyframe_positions.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_rename_timelines.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_scene_query.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_animation_layers.py" --disposable-editor "$port"
fi
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" != render-export ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_animation_repeat.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_animation_constraints_render.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_crossed_modifier_limits.py" --disposable-editor "$port" | tee "$smoke/crossed-limits.log"
  grep -F 'native crossed limit serial edits use destination rotation limits, exact undo redo and persistence verified' "$smoke/crossed-limits.log"
  grep -F 'native crossed limit batch uses each destination rotation limit, native history and persistence verified' "$smoke/crossed-limits.log"
  grep -F 'native crossed position limit edits preserve independent rotation and modifier keys, history and persistence verified' "$smoke/crossed-limits.log"
fi
;;
authoring)
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ]; then
  mapfile -t display_env < "$run/display.env"
  test "${#display_env[@]}" -eq 2
  DISPLAY="${display_env[0]}" XAUTHORITY="${display_env[1]}" "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_animation_layer_panel.py" \
    --disposable-editor "$port" --editor-pid "$(cat "$run/editor.pid")" --trace "$run/editor.log" --screenshot "$smoke/animation-layer-panel.png" | tee "$smoke/animation-layer-panel.log"
  grep -F 'native animation layer panel file save/load, source clip and undo passed' "$smoke/animation-layer-panel.log"
  grep -F 'native animation layer panel physical stack controls passed' "$smoke/animation-layer-panel.log"
  grep -F 'native animation layer fade panel, exact neutral undo and authored envelope persistence passed' "$smoke/animation-layer-panel.log"
  grep -F 'native animation layer panel physical controls, history, persistence and reset passed' "$smoke/animation-layer-panel.log"
  DISPLAY="${display_env[0]}" XAUTHORITY="${display_env[1]}" "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_pose_library_panel.py" \
    --disposable-editor "$port" --editor-pid "$(cat "$run/editor.pid")" --trace "$run/editor.log" --screenshot "$smoke/pose-library-panel.png"
  python3 "$GITHUB_WORKSPACE/tests/mcp_animation_layer_children.py" --disposable-editor "$port" --trace "$run/editor.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_rig_export.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_color_grading.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_grade_preset.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_color_warmth.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_color_lgg.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_color_rgb.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_color_contrast.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_shader_graph.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_shader_graph_spatial.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_shader_graph_gradient.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_shader_graph_channels.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_shader_graph_reuse.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_keyframe_delete_redo.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_key_create_redo.py" --disposable-editor "$port" --output-directory "$smoke/key-create-redo"
  python3 "$GITHUB_WORKSPACE/tests/mcp_key_create_redo_refs.py" --disposable-editor "$port" --output-directory "$smoke/key-create-redo-refs"
  python3 "$GITHUB_WORKSPACE/tests/mcp_project_frame_slots.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_delete_keyframes_bulk.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_particle_region.py" --disposable-editor "$port"
fi
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" != render-export ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_asset_diagnostics.py" --disposable-editor "$port"
fi
if [ "$ASSET_TESTS" = true ] && [ "$QA_SCOPE" = full ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_audio_controls.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_spatial_audio.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_audio_track_meter.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_audio_preview_fixture.py" --disposable-editor "$port" --fixture-directory "$smoke/audio-preview-fixture"
  python3 "$GITHUB_WORKSPACE/tests/mcp_audio_reactive.py" --disposable-editor "$port" --fixture-directory "$smoke/audio-reactive-fixture"
fi
;;
render)
if [ "$RENDER_BENCH" = true ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_render_bench.py" --disposable-editor "$port" \
    --revision "$GITHUB_SHA" --graphics "llvmpipe software OpenGL" \
    --objects 32 --repeats 7 --warmup 2 --profile --diagnose-scheduling
  python3 "$GITHUB_WORKSPACE/tests/mcp_render_batch_bench.py" --disposable-editor "$port" \
    --revision "$GITHUB_SHA" --graphics "llvmpipe software OpenGL" --groups 5 --objects 32
  python3 "$GITHUB_WORKSPACE/tests/mcp_render_batch_bench.py" --disposable-editor "$port" \
    --revision "$GITHUB_SHA" --graphics "llvmpipe software OpenGL" \
    --groups 7 --objects 32 --lights 4 --renderers standard realistic
fi
if [ "$RENDER_TESTS" = true ] && [ "$QA_SCOPE" != project-io ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_background.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_mode_visible.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_light_mode_visible.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_light_temperature.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_directional_lighting.py" --disposable-editor "$port" --output-directory "$smoke/directional-lighting" | tee "$smoke/directional-lighting.log"
  grep -F 'native directional lighting fixed-camera key and fill, exact geometry passes and history' "$smoke/directional-lighting.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_volumetric_shadow.py" --disposable-editor "$port" --output-directory "$smoke/volumetric-shadow" | tee "$smoke/volumetric-shadow.log"
  grep -F 'native volumetric shadow capability measured with direct and view-depth controls' "$smoke/volumetric-shadow.log"
  "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_fog_black_light_budget.py" --disposable-editor "$port" --report "$smoke/fog-black-light.json"
  "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_fog_depth_order.py" --disposable-editor "$port" --report "$smoke/fog-depth-order.json"
  "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_fog_spot_cone.py" --disposable-editor "$port" --output-directory "$smoke/fog-spot-cone"
  "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_sun_depth.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_block_palette_render.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_area_disk.py" --reference "$GITHUB_WORKSPACE/tests/area_disk_gl_reference.json" --neutral-output "$smoke/area-disk-neutral.json" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_projected_clear_clean.py" --disposable-editor "$port" --reference "$GITHUB_WORKSPACE/tests/projected_clear_gl_reference.json" --output "$smoke/projected-clear.json"
fi
if [ "$RENDER_TESTS" = true ] && [ "$QA_SCOPE" != render-export ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_save_preview.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_timeline_value_save.py" --disposable-editor "$port"
fi
if [ "$RENDER_TESTS" = true ] && [ "$QA_SCOPE" != project-io ]; then
  python3 "$GITHUB_WORKSPACE/tests/mcp_export_status.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_export_camera.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_camera_motion_blur.py" --disposable-editor "$port" --output-directory "$smoke/camera-motion-blur" | tee "$smoke/camera-motion-blur.log"
  grep -F 'native visible inactive camera matches active and pinned motion blur; static and authored cuts exact' "$smoke/camera-motion-blur.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_export_image_sequence.py" --disposable-editor "$port" --save-failure-root "$smoke"
  python3 "$GITHUB_WORKSPACE/tests/mcp_export_fractional_range.py" --disposable-editor "$port" --output-directory "$smoke/fractional-export" | tee "$smoke/fractional-export.log"
  grep -F 'native half-open fractional schedule context queue preview sequence and resume exact' "$smoke/fractional-export.log"
  "$RUNNER_TEMP/editor-venv/bin/python" "$GITHUB_WORKSPACE/tests/mcp_emission_glow_stale.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_smoke_visibility.py" --disposable-editor "$port" --output-directory "$smoke/smoke-visibility" | tee "$smoke/smoke-visibility.log"
  grep -F 'native standard smoke renders locally evolving density with exact outside scene' "$smoke/smoke-visibility.log"
  grep -F 'native standard smoke respects renderer visibility and inherited visibility' "$smoke/smoke-visibility.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_smoke_visibility.py" --disposable-editor "$port" --renderer realistic --output-directory "$smoke/smoke-visibility-realistic" | tee "$smoke/smoke-visibility-realistic.log"
  grep -F 'native realistic smoke renders locally evolving density with exact outside scene' "$smoke/smoke-visibility-realistic.log"
  grep -F 'native realistic smoke respects renderer visibility and inherited visibility' "$smoke/smoke-visibility-realistic.log"
  python3 "$GITHUB_WORKSPACE/tests/mcp_smoke_latent.py" --disposable-editor "$port" --output-directory "$smoke/smoke-latent" | tee "$smoke/smoke-latent.log"
  grep -F 'native each disabled smoke nondefault field preserved independently' "$smoke/smoke-latent.log"
  for smoke_renderer in standard realistic; do
    python3 "$GITHUB_WORKSPACE/tests/mcp_smoke_resume.py" --disposable-editor "$port" --renderer "$smoke_renderer" --output-directory "$smoke/smoke-resume-$smoke_renderer" | tee "$smoke/smoke-resume-$smoke_renderer.log"
    grep -F "native $smoke_renderer smoke resume preserves all frame bytes and actual replay work" "$smoke/smoke-resume-$smoke_renderer.log"
  done
  for smoke_renderer in standard realistic; do
    python3 "$GITHUB_WORKSPACE/tests/mcp_smoke_save_as.py" --disposable-editor "$port" --renderer "$smoke_renderer" --output-directory "$smoke/smoke-save-as-$smoke_renderer" | tee "$smoke/smoke-save-as-$smoke_renderer.log"
    grep -F "native $smoke_renderer baked smoke Save As preserves cache bytes and actual frames" "$smoke/smoke-save-as-$smoke_renderer.log"
  done
  python3 "$GITHUB_WORKSPACE/tests/mcp_export_diagnostics.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_cue_exports.py" --disposable-editor "$port"
  if [ "$SOURCE_MEDIA_KIT" = true ]; then
    python3 "$GITHUB_WORKSPACE/tests/mcp_audio_clip_export.py" --disposable-editor "$port" --source-media-kit
    python3 "$GITHUB_WORKSPACE/tests/mcp_video_skip_render.py" --disposable-editor "$port" --source-media-kit
  else
    python3 "$GITHUB_WORKSPACE/tests/mcp_audio_clip_export.py" --disposable-editor "$port"
  fi
  python3 "$GITHUB_WORKSPACE/tests/mcp_native_movie_hidden_audio.py" --disposable-editor "$port" --fixture-directory "$smoke/native-movie-audio"
  python3 "$GITHUB_WORKSPACE/tests/mcp_render_queue.py" --disposable-editor "$port"
  python3 "$GITHUB_WORKSPACE/tests/mcp_transport_backpressure.py" --disposable-editor "$port"
fi
;;
esac

cleanup
trap - EXIT
