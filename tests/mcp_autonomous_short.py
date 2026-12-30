import argparse
import base64
import json
import struct
import tempfile
import time
import urllib.request
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
opts = parser.parse_args()

url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(
        url,
        json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                    "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=240) as resp:
        reply = json.load(resp)
    assert "error" not in reply, reply
    res = reply["result"]
    if error:
        assert res.get("isError", False), (name, res)
        return res
    assert not res.get("isError", False), (name, res)
    if raw:
        return res
    return json.loads(res["content"][0]["text"])


def png_dims(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n" and data[-12:] == b"\x00\x00\x00\x00IEND\xaeB`\x82"
    return struct.unpack(">II", data[16:24])


with tempfile.TemporaryDirectory(prefix="minions-autonomous-short-") as tmp:
    root = Path(tmp)
    proj_dir = root / "short_project"
    call("project_action", action="new", name="autonomous-short", folder=str(proj_dir))

    # 1. Build chamber + protagonist + parented lantern prop + localized light + fog + camera rig
    floor = call("create_object", type="cube", name="chamber_floor",
                 values={"POS_X": 0, "POS_Y": 0, "POS_Z": -2, "SCA_X": 14, "SCA_Y": 14, "SCA_Z": 0.25})["save_id"]
    wall = call("create_object", type="cube", name="chamber_back_wall",
                values={"POS_X": 0, "POS_Y": 80, "POS_Z": 30, "SCA_X": 14, "SCA_Y": 0.5, "SCA_Z": 5})["save_id"]
    hero = call("create_object", type="character", name="protagonist",
                values={"POS_X": -24, "POS_Y": 0, "POS_Z": 0})["save_id"]
    lantern = call("create_object", type="cube", name="carried_lantern", parent_save_id=hero,
                   values={"POS_X": 10, "POS_Y": 0, "POS_Z": 18, "SCA_X": 0.4, "SCA_Y": 0.4, "SCA_Z": 0.4})["save_id"]
    call("apply_material_preset", save_id=lantern, preset_id="neon_emissive")

    # Smooth walk across frames 0..30
    for f, x in ((0, -24.0), (15, 0.0), (30, 24.0)):
        call("add_keyframe", save_id=hero, frame=f, values={"POS_X": x, "POS_Y": 0.0, "POS_Z": 0.0, "TRANSITION": "linear"})

    spot = call("create_object", type="spot_light", name="hero_key_spot",
                values={"POS_X": -40, "POS_Y": -60, "POS_Z": 70, "ROT_X": 35, "ROT_Z": -30, "LIGHT_STRENGTH": 2.2, "LIGHT_RANGE": 300})["save_id"]
    call("set_light_temperature", save_id=spot, kelvin=3800)
    call("set_environment", fog_show=True, fog_distance=180, fog_size=120)

    cam_rig = call("create_camera_rig", mode="dolly", target_save_id=hero, start_frame=0, end_frame=30, steps=4,
                   start_pos=[-60, -130, 32], end_pos=[60, -130, 32])
    cam = cam_rig["camera_save_id"]
    call("set_playback", marker=7, playing=False)
    print("1. autonomous short scene built", flush=True)

    # 2. Save verified checkpoint before motion audit
    cp = call("project_checkpoint", action="save", name="blocking_v1")
    assert cp["name"] == "blocking_v1" and len(cp["sha256"]) == 64
    listed = call("project_checkpoint", action="list")["checkpoints"]
    assert any(c["name"] == "blocking_v1" for c in listed)

    # 3. Read-only multiframe world-space sampling on BOTH hero and parented lantern
    motion = call("sample_timeline_motion", save_ids=[hero, lantern], start_frame=0, end_frame=30, step=5,
                  speed_spike_threshold=200, jerk_spike_threshold=5000)
    assert call("get_app_state")["timeline_marker"] == 7
    assert len(motion["timelines"]) == 2
    for rep in motion["timelines"]:
        assert rep["arc_length"] > 40.0, rep
        assert len(rep["speed_spikes"]) == 0 and len(rep["jerk_spikes"]) == 0, rep
    # Verify parented lantern moved in world space along with hero
    lantern_xs = [s["world_pos"][0] for s in motion["timelines"][1]["samples"]]
    assert lantern_xs[-1] - lantern_xs[0] > 40.0, lantern_xs

    # Positive control: introduce sudden teleport pop -> detector flags it -> restore checkpoint
    call("add_keyframe", save_id=hero, frame=16, values={"POS_X": 95.0, "POS_Y": 0.0, "POS_Z": 0.0})
    pop_motion = call("sample_timeline_motion", save_ids=[hero], frames=[14, 15, 16, 17], speed_spike_threshold=100)
    assert len(pop_motion["timelines"][0]["speed_spikes"]) >= 1, pop_motion
    restored = call("project_checkpoint", action="restore", name="blocking_v1")
    assert restored["restored"] is True
    clean_again = call("sample_timeline_motion", save_ids=[hero], start_frame=0, end_frame=30, step=5, speed_spike_threshold=200)
    assert len(clean_again["timelines"][0]["speed_spikes"]) == 0
    print("2. multiframe world sampling, parented motion, spike detection, and checkpoint restore passed", flush=True)

    # 4. A/B light off vs light on pixel verification with exact state restore
    lit_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=160, height=90, frame=15)
    call("set_timeline_values", save_id=spot, values={"LIGHT_STRENGTH": 0.0})
    unlit_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=160, height=90, frame=15)
    assert lit_raw["content"][1]["data"] != unlit_raw["content"][1]["data"]
    call("history_action", action="undo")
    relit_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=160, height=90, frame=15)
    assert relit_raw["content"][1]["data"] == lit_raw["content"][1]["data"]
    print("3. A/B light off/on pixel contribution and exact undo restore passed", flush=True)

    # 5. Stitched contact sheet across frames [0, 10, 20, 30]
    sheet_path = root / "contact_sheet.png"
    sheet_raw = call("render_contact_sheet", raw=True, camera_save_id=cam, frames=[0, 10, 20, 30],
                     columns=2, tile_width=160, tile_height=90, renderer="standard", save_path=str(sheet_path))
    sheet_meta = json.loads(sheet_raw["content"][0]["text"])
    assert sheet_meta["width"] == 320 and sheet_meta["height"] == 180
    assert len(sheet_meta["tiles"]) == 4
    assert all(t["delta_from_prev_tile"] > 0.001 for t in sheet_meta["tiles"][1:]), sheet_meta["tiles"]
    assert sheet_path.is_file() and png_dims(sheet_path.read_bytes()) == (320, 180)
    print("4. contact sheet stitched PNG and inter-frame motion deltas passed", flush=True)

    # 6. Save, reopen, and verify exact reference render + IDs
    saved = call("project_action", action="save")
    assert saved["saved"] is True
    ref_b64 = lit_raw["content"][1]["data"]
    call("project_action", action="open", path=saved["path"])
    reopened_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=160, height=90, frame=15)
    assert reopened_raw["content"][1]["data"] == ref_b64
    print("5. save/reopen exact reference render parity passed", flush=True)

    # 7. Async PNG sequence export + decode every output frame
    seq_dir = root / "final_png_seq"
    job = call("export_image_sequence", camera_save_id=cam, output_directory=str(seq_dir),
               start_frame=0, end_frame=4, fps=24, width=128, height=72, renderer="standard")
    for _ in range(180):
        st = call("get_export_status", job_id=job["job_id"])
        if st["terminal"]:
            break
        time.sleep(0.2)
    assert st["success"] and st["frames_done"] == st["total_frames"] and st["total_frames"] >= 4, st
    pngs = sorted(seq_dir.glob("frame_*.png"))
    assert len(pngs) == st["total_frames"], (len(pngs), st["total_frames"])
    for p in pngs:
        assert png_dims(p.read_bytes()) == (128, 72)
    print(f"6. async PNG sequence export ({len(pngs)} frames decoded and verified) passed", flush=True)

    # 8. Walk/Run/Turn/Reach motion library + Visibility/Occlusion + 180-deg Continuity + Manifest + Shader IR + EXR
    mp = call("list_motion_presets")
    ids = {p["id"] for p in mp["presets"]}
    assert {"walk", "run", "idle", "turn", "reach", "jump"}.issubset(ids), ids
    walk_res = call("apply_motion_preset", save_id=hero, preset_id="walk", start_frame=0, cycles=2, apply_root_stride=True)
    assert walk_res["keyframes_authored"] >= 12, walk_res
    co_star = call("create_object", type="character", name="co_star", values={"POS_X": 30, "POS_Y": 0, "POS_Z": 0})["save_id"]
    run_res = call("apply_motion_preset", save_id=co_star, preset_id="run", start_frame=0, cycles=1)
    assert run_res["keyframes_authored"] >= 10, run_res

    # Occlusion negative & positive controls
    vis_clear = call("check_camera_visibility", camera_save_id=cam, target_save_id=co_star)
    assert not vis_clear["occluded"] and vis_clear["visibility_fraction"] > 0.5, vis_clear
    blocker = call("create_object", type="cube", name="cam_blocker",
                   values={"POS_X": 30, "POS_Y": -60, "POS_Z": 16, "SCA_X": 6, "SCA_Y": 0.5, "SCA_Z": 6})["save_id"]
    vis_blocked = call("check_camera_visibility", camera_save_id=cam, target_save_id=co_star)
    assert vis_blocked["visibility_fraction"] < vis_clear["visibility_fraction"] or vis_blocked["occluded"], vis_blocked
    call("delete_timeline", save_id=blocker)

    # 180-degree continuity check
    cam_opposite = call("create_object", type="camera", name="cam_opposite", values={"POS_X": 0, "POS_Y": 130, "POS_Z": 32})["save_id"]
    cont = call("check_shot_continuity", subject_a_save_id=hero, subject_b_save_id=co_star,
                camera_a_save_id=cam, camera_b_save_id=cam_opposite)
    assert cont["crossed_180_axis"] is True, cont

    # Production manifest
    call("production_manifest", action="add_shot", shot={"id": "shot_01", "frame_start": 0, "frame_end": 30, "camera_id": cam, "review_status": "draft"})
    call("production_manifest", action="update_shot_status", shot_id="shot_01", review_status="approved")
    mf = call("production_manifest", action="get")["manifest"]
    assert mf["shots"][0]["review_status"] == "approved"

    # Shader IR GLSL + HLSL compilation
    ir = call("compile_shader_graph_ir", save_id=lantern, target="both")
    assert "eval_material_graph" in ir["glsl"] and "eval_material_graph" in ir["hlsl"]

    # Linear Float32 OpenEXR export
    exr_file = root / "hero_linear.exr"
    exr_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=128, height=72, frame=0, exr_path=str(exr_file))
    assert exr_file.is_file() and exr_file.read_bytes()[:4] == b"\x76\x2f\x31\x01"
    print("7. walk/run motion library, occlusion, 180-deg continuity, manifest, shader IR, and OpenEXR passed", flush=True)

print("AUTONOMOUS SHORT PRODUCTION BENCHMARK PASSED 100%!", flush=True)
