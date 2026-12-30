import argparse
import json
from pathlib import Path
import tempfile
import time
import shutil
import subprocess
import urllib.request


parser = argparse.ArgumentParser(description="native cue export regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result



def wait(predicate):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(0.2)
    raise AssertionError("native export deadline")


def terminal(job):
    return wait(lambda: s if (s := call("get_export_status", job_id=job))["terminal"] else None)


def video_file(path, frames, fps):
    assert path.is_file() and path.stat().st_size > 16
    with path.open("rb") as file:
        assert file.read(16)[4:8] == b"ftyp"
    if ffprobe := shutil.which("ffprobe"):
        probe = json.loads(subprocess.check_output([ffprobe, "-v", "error", "-select_streams", "v:0",
            "-count_frames", "-show_entries", "stream=nb_read_frames,r_frame_rate,width,height",
            "-of", "json", str(path)]))["streams"][0]
        assert int(probe["nb_read_frames"]) == frames and probe["r_frame_rate"] == f"{fps}/1", probe
        assert (probe["width"], probe["height"]) == (96, 64)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-cue-export-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="cue export", folder=str(root / "project"))
    cam = call("create_object", type="camera", name="camera")["save_id"]
    call("camera_look_at", save_id=cam, pos=[0,-160,90], target=[0,0,0])
    cube = call("create_object", type="cube", name="cube")["save_id"]
    call("add_keyframe", save_id=cube, frame=0, values={"POS_X": -20, "transition": "linear"})
    call("add_keyframe", save_id=cube, frame=8, values={"POS_X": 20})
    call("set_playback", marker=1, playing=False)
    call("select_timelines", save_ids=[cam])
    cue_a = call("timeline_markers", action="create", name="in", frame=2, color_index=0)["marker_save_id"]
    cue_b = call("timeline_markers", action="create", name="out", frame=5, color_index=0)["marker_save_id"]
    numeric = {"start_frame": 2, "end_frame": 5}
    cues = {"start_marker_save_id": cue_a, "end_marker_save_id": cue_b}
    region = {"use_timeline_region": True}
    saved = Path(call("project_action", action="save")["path"])
    doc = json.loads(saved.read_text(encoding="utf-8"))
    doc["project"]["timeline"]["region_start"] = 2
    doc["project"]["timeline"]["region_end"] = 5
    saved.write_text(json.dumps(doc), encoding="utf-8")
    assert call("project_action", action="open", path=str(saved))["loaded"]
    wait(lambda: call("get_app_state")["assets_ready"] and not call("get_app_state")["window_state"])
    call("select_timelines", save_ids=[cam])
    call("set_playback", marker=1, playing=False)
    saved = Path(call("project_action", action="save")["path"])
    source = saved.read_bytes()
    before = call("get_app_state")
    prior_scene = call("list_timelines")["timelines"]
    fps = 24
    options = dict(camera_save_id=cam, renderer="quick", width=96, height=64, fps=fps)
    planned = call("get_shot_context", camera_save_id=cam, fps=fps, **numeric)["video_range"]
    assert planned == call("get_shot_context", camera_save_id=cam, fps=fps, **cues)["video_range"]
    assert planned == call("get_shot_context", camera_save_id=cam, fps=fps, **region)["video_range"]
    count = planned["output_frames"]
    assert 1 <= count <= 10
    call("render_queue_control", action="clear")
    empty = call("render_queue_status")
    invalid = [
        {"start_marker_save_id": cue_a},
        {"end_marker_save_id": cue_b},
        {"start_marker_save_id": cue_b, "end_marker_save_id": cue_a},
        {"start_marker_save_id": cue_a, "end_marker_save_id": cue_a},
        {"start_marker_save_id": cube, "end_marker_save_id": cue_b},
        dict(cues, start_frame=2),
        dict(cues, use_timeline_region=True),
        dict(region, end_frame=5),
        {"use_timeline_region": "yes"},
    ]
    for bad in invalid:
        missing = root / "rejected-parent"
        call("export_video", output_path=str(missing / "bad.mp4"), **options, **bad, error=True)
        assert not missing.exists()
        png = root / "rejected-png"
        call("export_image_sequence", output_directory=str(png), **options, **bad, error=True)
        assert not png.exists()
        valid_job = dict(options, output_path=str(root / "valid.mp4"), **numeric)
        bad_job = dict(options, output_path=str(root / "bad.mp4"), **bad)
        call("render_queue_add", jobs=[valid_job, bad_job], error=True)
        assert call("render_queue_status") == empty
        assert not Path(valid_job["output_path"]).exists() and not Path(bad_job["output_path"]).exists()
    assert call("get_app_state") == before or all(call("get_app_state")[field] == before[field] for field in
        ("project_changed", "timeline_marker", "selected_save_ids", "project_video_width", "project_video_height"))
    pixels = []
    plans = []
    for name, bounds in (("numeric", numeric), ("markers", cues), ("region", region)):
        directory = root / name
        started = call("export_image_sequence", output_directory=str(directory), **options, **bounds)
        final = terminal(started["job_id"])
        assert final["success"] and final["frames_done"] == final["total_frames"] == count, final
        plans.append(final["plan"])
        files = sorted(directory.glob("*.png"))
        assert len(files) == count
        images = [file.read_bytes() for file in files]
        assert all(data[:8] == b"\x89PNG\r\n\x1a\n" for data in images)
        pixels.append(images)
    assert pixels[0] == pixels[1] == pixels[2] and plans[0] == plans[1] == plans[2]
    assert plans[0]["start_frame"] == 2 and plans[0]["end_frame"] == 5
    direct = root / "direct.mp4"
    started = call("export_video", output_path=str(direct), include_audio=False, **options, **cues)
    final = terminal(started["job_id"])
    assert final["success"] and final["frames_done"] == final["total_frames"] == count, final
    assert final["plan"]["start_frame"] == 2 and final["plan"]["end_frame"] == 5
    video_file(direct, count, fps)
    jobs = [dict(options, output_path=str(root / f"queued-{i}.mp4"), include_audio=False, **bounds)
            for i, bounds in enumerate((cues, region))]
    queued = call("render_queue_add", jobs=jobs)
    assert len(queued["jobs"]) == 2
    for job in queued["jobs"]:
        assert job["total_frames"] == count
        assert job["options"]["start_frame"] == 2 and job["options"]["end_frame"] == 5
        assert not any(key in job["options"] for key in (*cues, *region))
    call("render_queue_control", action="start")
    def queue_finished():
        q = call("render_queue_status")
        return q if all(job["state"] in ("succeeded", "failed", "cancelled") for job in q["jobs"]) else None
    done = wait(queue_finished)
    for job in done["jobs"]:
        assert job["state"] == "succeeded" and job["frames_done"] == count, done
        video_file(Path(job["output_path"]), count, fps)
    call("render_queue_control", action="clear")
    after = call("get_app_state")
    for field in ("project_changed", "timeline_marker", "selected_save_ids", "project_video_width", "project_video_height"):
        assert after[field] == before[field], (field, before[field], after[field])
    assert saved.read_bytes() == source and call("list_timelines")["timelines"] == prior_scene
    print("native cue and selected-region exports match exact numeric PNGs, direct video, immutable queued ranges and atomic rejection")
