import argparse
import json
import struct
import tempfile
import urllib.request
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
opts = parser.parse_args()

url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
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
    return json.loads(res["content"][0]["text"])


with tempfile.TemporaryDirectory(prefix="minions-prod-matrix-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="prod-matrix", folder=str(root / "proj"))

    # 0. Verify every array property across all MCP tools declares "items"
    rid += 1
    req = urllib.request.Request(
        url,
        json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/list", "params": {}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        tools_list = json.load(resp)["result"]["tools"]
    assert len(tools_list) >= 156, len(tools_list)
    for t in tools_list:
        props = t.get("inputSchema", {}).get("properties", {})
        for pname, pdef in props.items():
            if pdef.get("type") == "array":
                assert "items" in pdef, (t["name"], pname, pdef)
    print(f"0. schema check passed for all {len(tools_list)} MCP tools", flush=True)

    # 1. Two rigs + hand-held prop + DAG validation + AABB clearance positive & negative
    floor = call("create_object", type="cube", name="ground_slab",
                 values={"POS_X": 0, "POS_Y": 0, "POS_Z": -2, "SCA_X": 20, "SCA_Y": 20, "SCA_Z": 0.25})["save_id"]
    rig_a = call("create_object", type="character", name="actor_a",
                 values={"POS_X": -20, "POS_Y": 0, "POS_Z": 0})["save_id"]
    rig_b = call("create_object", type="character", name="actor_b",
                 values={"POS_X": 20, "POS_Y": 0, "POS_Z": 0})["save_id"]
    prop = call("create_object", type="cube", name="handoff_cube", parent_save_id=rig_a,
                values={"POS_X": 8, "POS_Y": 0, "POS_Z": 14, "SCA_X": 0.35, "SCA_Y": 0.35, "SCA_Z": 0.35})["save_id"]
    cape = call("create_object", type="cube", name="actor_a_cape", parent_save_id=rig_a,
                values={"POS_X": 0, "POS_Y": -4, "POS_Z": 18, "SCA_X": 0.5, "SCA_Y": 0.1, "SCA_Z": 0.8})["save_id"]
    foot_ctrl = call("create_object", type="cube", name="foot_ik_ctrl",
                     values={"POS_X": -20, "POS_Y": 0, "POS_Z": 0, "SCA_X": 0.2, "SCA_Y": 0.2, "SCA_Z": 0.2})["save_id"]

    dag = call("validate_rig_dag")
    assert dag["valid"] is True and dag["node_count"] >= 5 and dag["edge_count"] >= 2, dag

    # Move actor_a toward actor_b (colliding at frame 10, clear at frame 0)
    call("add_keyframe", save_id=rig_a, frame=0, values={"POS_X": -30, "POS_Y": 0, "POS_Z": 0})
    call("add_keyframe", save_id=rig_a, frame=10, values={"POS_X": 20, "POS_Y": 0, "POS_Z": 0})
    col = call("analyze_motion_clearance", save_ids=[rig_a], obstacle_save_ids=[rig_b],
               start_frame=0, end_frame=10, step=2, half_extent=8.0)
    assert col["clear"] is False and col["collision_count"] >= 1 and col["max_penetration"] > 1.0, col

    # Separate actor_a path -> clear
    call("add_keyframe", save_id=rig_a, frame=10, values={"POS_X": -10, "POS_Y": 0, "POS_Z": 0})
    clr = call("analyze_motion_clearance", save_ids=[rig_a], obstacle_save_ids=[rig_b],
               start_frame=0, end_frame=10, step=2, half_extent=8.0)
    assert clr["clear"] is True and clr["collision_count"] == 0, clr
    print("1. two rigs, DAG validation, and AABB clearance positive/negative passed", flush=True)

    # 2. Spring secondary motion + foot-lock eliminating foot slide
    sp = call("apply_spring_dynamics", save_id=cape, target_save_id=rig_a,
              start_frame=0, end_frame=10, step=2, stiffness=35.0, damping=5.0, mode="rotation_lag")
    assert sp["keyframes_written"] >= 5 and sp["max_displacement"] > 0.1, sp

    call("add_keyframe", save_id=foot_ctrl, frame=0, values={"POS_X": -20, "POS_Y": 0, "POS_Z": 0.0})
    call("add_keyframe", save_id=foot_ctrl, frame=10, values={"POS_X": -12, "POS_Y": 0, "POS_Z": 0.0})
    fl = call("lock_foot_contact", save_id=foot_ctrl, start_frame=0, end_frame=10, step=2, ground_z=0.0)
    assert fl["keyframes_written"] >= 5 and abs(fl["plant_x"] - (-20.0)) < 0.01, fl
    mot = call("sample_timeline_motion", save_ids=[foot_ctrl], start_frame=0, end_frame=10, step=2,
               check_foot_slide=True, ground_z=0.0, foot_slide_threshold=0.05)
    assert len(mot["timelines"][0]["foot_slides"]) == 0, mot
    print("2. spring secondary dynamics and foot contact lock passed", flush=True)

    # 3. 3-shot sequence + 180-deg continuity + production manifest + contact sheet
    cam1 = call("create_object", type="camera", name="shot_1_wide",
                values={"POS_X": 0, "POS_Y": -120, "POS_Z": 30, "ROT_X": 8, "ROT_Z": 0})["save_id"]
    cam2 = call("create_object", type="camera", name="shot_2_ots_a",
                values={"POS_X": -40, "POS_Y": -90, "POS_Z": 26, "ROT_X": 6, "ROT_Z": -20})["save_id"]
    cam3 = call("create_object", type="camera", name="shot_3_ots_b",
                values={"POS_X": 40, "POS_Y": -90, "POS_Z": 26, "ROT_X": 6, "ROT_Z": 20})["save_id"]
    c12 = call("check_shot_continuity", subject_a_save_id=rig_a, subject_b_save_id=rig_b,
               camera_a_save_id=cam1, camera_b_save_id=cam2)
    c23 = call("check_shot_continuity", subject_a_save_id=rig_a, subject_b_save_id=rig_b,
               camera_a_save_id=cam2, camera_b_save_id=cam3)
    assert c12["crossed_180_axis"] is False and c23["crossed_180_axis"] is False, (c12, c23)

    for idx, (cid, fs, fe) in enumerate(((cam1, 0, 10), (cam2, 10, 20), (cam3, 20, 30)), 1):
        call("production_manifest", action="add_shot",
             shot={"id": f"shot_{idx:02d}", "camera_save_id": cid, "frame_start": fs, "frame_end": fe, "review_status": "approved"})
    mf = call("production_manifest", action="get")["manifest"]
    assert len(mf["shots"]) == 3, mf

    cs_path = str(root / "matrix_sheet.png")
    cs = call("render_contact_sheet", camera_save_id=cam1, frames=[0, 5, 10],
              columns=3, tile_width=160, tile_height=90, renderer="quick", save_path=cs_path)
    assert Path(cs_path).is_file() and len(cs["tiles"]) == 3
    print("3. 3-shot continuity, production manifest, and contact sheet passed", flush=True)

    # 4. Audio track fade/pan envelope
    aud = call("create_object", type="audio", name="score_bed")["save_id"]
    env = call("configure_audio_envelope", save_id=aud, fade_in_seconds=0.5, fade_out_seconds=0.75,
               pan=-0.5, fade_curve="equal_power")
    assert abs(env["fade_in_seconds"] - 0.5) < 1e-6 and abs(env["fade_out_seconds"] - 0.75) < 1e-6
    assert env["left_gain"] > env["right_gain"] and env["fade_curve"] == "equal_power"
    print("4. native audio fade/pan envelope passed", flush=True)

    # 5. Physical area light + local volume + GPU-verified Shader IR + Native HDR OpenEXR
    key = call("create_object", type="spot_light", name="matrix_key",
               values={"POS_X": -30, "POS_Y": -50, "POS_Z": 60, "LIGHT_STRENGTH": 3.0, "LIGHT_RANGE": 250})["save_id"]
    phys = call("evaluate_physical_lighting", light_save_id=key, emitter_radius=6.0,
                surface_pos=[0, 0, 0], surface_normal=[0, 0, 1],
                volume_box={"min": [-25, -25, 0], "max": [25, 25, 50], "sigma_a": 0.02, "sigma_s": 0.08, "anisotropy_g": 0.4, "steps": 48},
                ray_origin=[0, -60, 16], ray_dir=[0, 1, 0], ray_distance=120)
    assert phys["area_irradiance"] > 0.0 and phys["penumbra_half_angle_deg"] > 1.0, phys
    assert 0.0 < phys["volume"]["transmittance"] < 1.0 and phys["volume"]["in_scattered"][0] > 0.0, phys

    call("apply_material_preset", save_id=prop, preset_id="brushed_metal")
    ir = call("compile_shader_graph_ir", save_id=prop, target="both", verify_gpu=True)
    assert ir["gpu_verified"] is True and ir["gpu_backend"] in ("opengl", "d3d11"), ir

    exr_path = str(root / "hdr_shot.exr")
    hdr = call("render_camera_frame", camera_save_id=cam1, frame=5, width=160, height=90,
               renderer="realistic", samples=2, exr_path=exr_path)
    exr_bytes = Path(exr_path).read_bytes()
    assert struct.unpack("<II", exr_bytes[:8]) == (20000630, 2)
    assert hdr["exr_source"] in ("hdr_float32", "hdr_float16", "srgb_linearized"), hdr
    print(f"5. physical lighting, GPU-verified shader IR ({ir['gpu_backend']}), and EXR ({hdr['exr_source']}) passed", flush=True)

    # 6. Large-world streaming & LOD frustum culling plan
    stream = call("plan_world_streaming", camera_save_id=cam1, chunk_radius=16,
                  lod0_dist=96, lod1_dist=192, lod2_dist=320, max_render_dist=480, max_active_chunks=200)
    assert stream["total_evaluated"] == 1089 and stream["frustum_culled"] > 200
    assert stream["active_chunks"] <= 200 and stream["estimated_vertex_ratio"] < 0.35, stream
    print("6. world chunk LOD and frustum culling plan passed", flush=True)

    # 7. Stress scene (30 extra props) + save/reopen integrity
    extra_ids = []
    for i in range(30):
        cid = call("create_object", type="cube", name=f"stress_prop_{i:02d}",
                   values={"POS_X": (i % 6) * 14 - 35, "POS_Y": (i // 6) * 14 + 20, "POS_Z": 4,
                           "SCA_X": 0.4, "SCA_Y": 0.4, "SCA_Z": 0.4})["save_id"]
        extra_ids.append(cid)
    snap_before = call("get_scene_snapshot")
    proj_file = str(root / "proj" / "prod-matrix.miproject")
    call("project_action", action="save", path=proj_file)
    call("project_action", action="open", path=proj_file)
    snap_after = call("get_scene_snapshot")
    assert snap_after["total_timelines"] == snap_before["total_timelines"], (snap_before["total_timelines"], snap_after["total_timelines"])
    print("7. stress scene save/reopen integrity passed", flush=True)

print("PRODUCTION MATRIX SUITE PASSED 100%!", flush=True)
