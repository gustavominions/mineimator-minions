import argparse
import base64
import json
import struct
import tempfile
import urllib.request
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--benchmark-4k", action="store_true")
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


def png_size(png_bytes):
    assert png_bytes[:8] == b"\x89PNG\r\n\x1a\n"
    w, h = struct.unpack(">II", png_bytes[16:24])
    return w, h


with tempfile.TemporaryDirectory(prefix="minions-roadmap-suite-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="roadmap-suite", folder=str(root / "proj"))

    # 1. Introspect capabilities
    caps = call("introspect_capabilities")
    assert caps["material_graph"]["max_version"] == 10
    assert "fbm_noise" in caps["material_graph"]["ops"]
    assert "blend_overlay" in caps["material_graph"]["ops"]
    assert "cube_3d" in caps["lut_formats"]
    assert "vectorscope" in caps["scopes"]
    print("1. introspect_capabilities passed", flush=True)

    # 2. Material V10 + Preset Library + Compile Cache
    cube = call("create_object", type="cube", name="hero cube", values={"POS_X": 0, "POS_Y": 0, "POS_Z": 8})["save_id"]
    presets = call("list_material_presets")
    assert len(presets["presets"]) >= 8
    applied = call("apply_material_preset", save_id=cube, preset_id="rough_stone")
    assert applied["changed"] and applied["graph"]["version"] == 10
    # Re-list presets -> cache hits should have increased
    presets2 = call("list_material_presets")
    assert presets2["compile_cache"]["hits"] > presets["compile_cache"]["hits"]
    call("history_action", action="undo")
    assert call("get_shader_graph", save_id=cube)["graph"] is None
    call("history_action", action="redo")
    assert call("get_shader_graph", save_id=cube)["graph"]["version"] == 10
    print("2. V10 material graph, preset library, compile cache, and undo/redo passed", flush=True)

    # 3. Studio lighting rig + Cinema camera rig + Lens presets
    rig = call("create_lighting_rig", preset="three_point", target_save_id=cube, distance=100)
    assert len(rig["lights"]) == 3
    cam_rig = call("create_camera_rig", mode="dolly_zoom", target_save_id=cube, start_frame=0, end_frame=40, steps=5, radius=120, focal_mm=50)
    cam = cam_rig["camera_save_id"]
    assert len(cam_rig["frames"]) == 5
    lens_presets = call("get_lens_presets")
    assert len(lens_presets["lenses"]) >= 7 and len(lens_presets["aspects"]) >= 5
    lp = call("apply_lens_preset", camera_save_id=cam, lens_preset="prime_85mm", aspect_preset="scope_239")
    assert lp["focal_mm"] == 85.0 and lp["width"] == 2048 and lp["height"] == 858
    print("3. lighting rig, dolly_zoom camera rig, and lens/aspect presets passed", flush=True)

    # 4. Color grading presets + Scopes (waveform/vectorscope) + Region crop + 3D .cube LUT
    grade_presets = call("list_grade_presets")
    assert len(grade_presets["presets"]) >= 7
    call("apply_named_grade_preset", preset_id="cinematic_teal_orange")
    call("history_action", action="undo")
    call("apply_named_grade_preset", preset_id="neutral_reset")

    lut_file = root / "invert_1d.cube"
    lut_file.write_text("TITLE \"Test Invert\"\nLUT_1D_SIZE 2\n1.0 1.0 1.0\n0.0 0.0 0.0\n", encoding="utf-8")
    plain_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=160, height=90, frame=0, scopes=True)
    plain_meta = json.loads(plain_raw["content"][0]["text"])
    assert len(plain_meta["scopes"]["waveform"]) == 32
    assert plain_meta["scopes"]["vectorscope"]["visible_pixels"] == 160 * 90
    assert len(plain_meta["scopes"]["vectorscope"]["hue_sectors"]) == 12

    lut_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=160, height=90, frame=0, lut_path=str(lut_file), lut_intensity=1.0)
    lut_meta = json.loads(lut_raw["content"][0]["text"])
    assert lut_meta["lut_applied"] and lut_meta["lut_type"] == "1d"
    assert lut_raw["content"][1]["data"] != plain_raw["content"][1]["data"]

    reg_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=160, height=90, frame=0, region=[0.25, 0.25, 0.5, 0.5])
    reg_png = base64.b64decode(reg_raw["content"][1]["data"])
    assert png_size(reg_png) == (80, 45)
    print("4. grade presets, waveform/vectorscope scopes, .cube LUT, and region crop passed", flush=True)

    # 5. Shift keyframes + Align timelines
    c1 = call("create_object", type="cube", name="align-1", values={"POS_X": 0, "POS_Y": 0, "POS_Z": 10})["save_id"]
    c2 = call("create_object", type="cube", name="align-2", values={"POS_X": 20, "POS_Y": 0, "POS_Z": 30})["save_id"]
    c3 = call("create_object", type="cube", name="align-3", values={"POS_X": 100, "POS_Y": 0, "POS_Z": 50})["save_id"]
    dist = call("align_timelines", save_ids=[c1, c2, c3], axis="x", mode="distribute")
    xs = [u["POS_X"] for u in dist["updated"]]
    assert xs == [0.0, 50.0, 100.0], xs
    gnd = call("align_timelines", save_ids=[c1, c2], axis="z", mode="ground")
    assert all(u["POS_Z"] == 0.0 for u in gnd["updated"])
    call("add_keyframe", save_id=c1, frame=10, values={"POS_X": 10})
    call("add_keyframe", save_id=c1, frame=20, values={"POS_X": 40})
    shifted = call("shift_keyframes", save_ids=[c1], start_frame=10, end_frame=20, delta_frames=5)
    assert shifted["changed"] == 2
    frames = sorted(k["frame"] for k in call("get_timeline", save_id=c1)["keyframes"])
    assert 15 in frames and 25 in frames, frames
    print("5. shift_keyframes and align_timelines passed", flush=True)

    # 6. Render preflight + Compact scene snapshot + Atomic batch_execute rollback
    pf = call("render_preflight", camera_save_id=cam, start_frame=0, end_frame=40, output_path=str(root / "out.mp4"))
    assert pf["ready"] is True and pf["camera_save_id"] == cam
    snap = call("get_scene_snapshot")
    assert len(snap["cameras"]) >= 1 and len(snap["lights"]) >= 3 and snap["total_timelines"] >= 8
    before_count = snap["total_timelines"]
    batch_fail = call("batch_execute", error=True, rollback_on_error=True, steps=[
        {"tool": "create_object", "arguments": {"type": "cube", "name": "temp-rollback-cube"}},
        {"tool": "apply_material_preset", "arguments": {"save_id": "NONEXISTENT_ID", "preset_id": "brushed_metal"}},
    ])
    batch_fail_obj = json.loads(batch_fail["content"][0]["text"])
    assert batch_fail_obj["rolled_back"] is True and batch_fail_obj["undone_actions"] >= 1
    assert call("get_scene_snapshot")["total_timelines"] == before_count
    print("6. render_preflight, get_scene_snapshot, and batch_execute rollback passed", flush=True)

    # 7. Native GPU render passes, selective HSL, bilateral denoiser, HDRI env, retarget_pose, smooth_keyframes, PNG resume
    pass_dir = root / "passes"
    ep = call("export_render_passes", camera_save_id=cam, output_directory=str(pass_dir), prefix="shot1",
              passes=["combined", "depth", "normal", "shadows"], width=128, height=72, renderer="standard", frame=0)
    assert len(ep["exported"]) == 4
    for item in ep["exported"]:
        p = Path(item["path"])
        assert p.is_file() and p.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"

    hsl_raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard", width=128, height=72, frame=0,
                   selective_hsl={"target_hue_deg": 200, "hue_width_deg": 60, "hue_shift_deg": 90, "saturation_mul": 1.3},
                   denoise={"strength": 0.5, "radius": 1, "color_sigma": 0.15})
    assert png_size(base64.b64decode(hsl_raw["content"][1]["data"])) == (128, 72)

    hdri = call("configure_hdri_environment", rotation=45.0, indirect_lighting=True, indirect_bounces=2, fog_show=True)
    assert hdri["background_image_rotation"] == 45.0 and hdri["indirect_lighting"] is True

    ch1 = call("create_object", type="character", name="char-src")["save_id"]
    ch2 = call("create_object", type="character", name="char-dst", values={"POS_X": 30})["save_id"]
    rt = call("retarget_pose", source_save_id=ch1, target_save_id=ch2)
    assert rt["matched_count"] >= 4, rt

    sm = call("smooth_keyframes", save_id=c1, start_frame=0, end_frame=30, transition="easeinoutcubic")
    assert sm["updated"] >= 2, sm

    # PNG sequence resume without overwriting existing valid frame_1.png
    seq_dir = root / "resume-seq"
    seq_dir.mkdir()
    still = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="quick", width=96, height=64, frame=0)
    sentinel_png = base64.b64decode(still["content"][1]["data"], validate=True)
    assert png_size(sentinel_png) == (96,64)
    (seq_dir / "frame_1.png").write_bytes(sentinel_png)
    job = call("export_image_sequence", camera_save_id=cam, output_directory=str(seq_dir),
               start_frame=0, end_frame=2, fps=30, width=96, height=64, renderer="quick", resume_existing=True)
    import time
    for _ in range(120):
        st = call("get_export_status", job_id=job["job_id"])
        if st["terminal"]:
            break
        time.sleep(0.2)
    assert st["success"] and st["skipped_frames"] >= 1, st
    assert (seq_dir / "frame_1.png").read_bytes() == sentinel_png
    wrong_size = Path(ep["exported"][0]["path"]).read_bytes()
    assert png_size(wrong_size) == (128,72)
    broken = bytearray(sentinel_png)
    offset = 8
    while offset + 12 <= len(broken):
        length = int.from_bytes(broken[offset:offset+4], "big")
        if broken[offset+4:offset+8] == b"IDAT" and length:
            broken[offset+8] ^= 0xff
            break
        offset += 12 + length
    else:
        raise AssertionError("native PNG lacks IDAT")
    assert bytes(broken[:8]) == sentinel_png[:8] and bytes(broken[-12:]) == sentinel_png[-12:]
    for label, frame in (("wrong-size",wrong_size),("bad-idat",bytes(broken))):
        rejected = root / label
        rejected.mkdir()
        occupied = rejected / "frame_1.png"
        occupied.write_bytes(frame)
        job = call("export_image_sequence", camera_save_id=cam, output_directory=str(rejected),
                   start_frame=0, end_frame=2, fps=30, width=96, height=64, renderer="quick", resume_existing=True)
        for _ in range(120):
            st = call("get_export_status", job_id=job["job_id"])
            if st["terminal"]:
                break
            time.sleep(0.2)
        assert st["state"] == "failed" and st["skipped_frames"] == 0, st
        assert occupied.read_bytes() == frame and not (rejected/"frame_2.png").exists()
    print("7. render passes, selective HSL, denoiser, HDRI, retarget_pose, smooth_keyframes, and PNG resume passed", flush=True)

    # 8. Real GPU Benchmark (1080p & 4K)
    if opts.benchmark_4k:
        for label, w, h, mode, samples in (
            ("1080p_quick", 1920, 1080, "quick", 1),
            ("1080p_standard", 1920, 1080, "standard", 1),
            ("1080p_realistic_4spp", 1920, 1080, "realistic", 4),
            ("4K_standard", 3840, 2160, "standard", 1),
            ("4K_realistic_4spp", 3840, 2160, "realistic", 4),
        ):
            r = call("render_camera_frame", raw=True, camera_save_id=cam, renderer=mode, width=w, height=h, frame=0, samples=samples, profile=True)
            m = json.loads(r["content"][0]["text"])
            t = m["timing_ms"]
            print(f"GPU_BENCH {label} ({w}x{h} {mode} {samples}spp): total={t['total']:.1f}ms render={t['render']:.1f}ms readback={t['readback_encode']:.1f}ms", flush=True)

print("ROADMAP SUITE PASSED 100%!", flush=True)
