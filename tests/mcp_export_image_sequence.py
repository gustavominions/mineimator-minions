import argparse
import base64
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request


parser = argparse.ArgumentParser(description="native PNG sequence regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if error or raw:
        return result
    return json.loads(result["content"][0]["text"])


def wait(predicate, timeout=180):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = predicate()
        if state:
            return state
        time.sleep(0.05)
    raise AssertionError("PNG sequence did not reach expected state")


def export_status(job_id):
    return call("get_export_status", job_id=job_id)


def terminal(job_id):
    return wait(lambda: (state if (state := export_status(job_id))["state"] not in ("starting", "running") else None))


def png(path):
    data = path.read_bytes()
    assert data.startswith(b"\x89PNG\r\n\x1a\n") and data.endswith(bytes.fromhex("0000000049454e44ae426082"))
    assert struct.unpack(">II", data[16:24]) == (97, 65), path
    return data


with tempfile.TemporaryDirectory(prefix="minions-png-sequence-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="png-sequence", folder=str(root / "project"))
    camera_a = call("create_object", type="camera", name="sequence A")["save_id"]
    camera_b = call("create_object", type="camera", name="sequence B")["save_id"]
    cube = call("create_object", type="cube", name="animated cube",
                values={"SCA_X": 5, "SCA_Y": 5, "SCA_Z": 5, "RGB_MUL": "#FF0000"})["save_id"]
    call("camera_look_at", save_id=camera_a, pos=[0, -180, 50], target=[0, 0, 20])
    call("camera_look_at", save_id=camera_b, pos=[0, 180, 50], target=[0, 0, 20])
    call("add_keyframe", save_id=cube, frame=0, values={"POS_X": -20, "TRANSITION": "linear"})
    call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 20})
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=7, tempo=30, playing=False)
    project = Path(call("project_action", action="save")["path"])
    source = project.read_bytes()
    wait(lambda: call("render_queue_status")["editor_idle"])
    before = call("get_app_state")
    assert not before["project_changed"] and before["project_tempo"] == 30 and before["timeline_marker"] == 7
    previous = before["active_camera_save_id"]
    assert previous in (camera_a, camera_b)
    camera = camera_b if previous == camera_a else camera_a

    def restored():
        wait(lambda: call("render_queue_status")["editor_idle"])
        app = call("get_app_state")
        for key in ("active_camera_save_id", "project_changed", "project_video_width",
                    "project_video_height", "timeline_marker", "project_tempo"):
            assert app[key] == before[key], (key, app[key], before[key])
        assert project.read_bytes() == source

    references = []
    for frame in (2, 3, 4):
        result = call("render_camera_frame", camera_save_id=camera, renderer="quick",
                      width=97, height=65, frame=frame, remove_background=True, raw=True)
        image = base64.b64decode(result["content"][1]["data"], validate=True)
        assert struct.unpack(">II", image[16:24]) == (97, 65)
        references.append(image)
    assert len(set(references)) == 3, "animated reference PNGs did not differ"
    restored()
    base = dict(camera_save_id=camera, width=97, height=65, fps=30,
                renderer="quick", start_frame=2, end_frame=5, remove_background=True)
    existing = root / "occupied"
    existing.mkdir()
    sentinel = existing / "keep.png"
    sentinel.write_bytes(b"unrelated disposable file")
    unchanged = sentinel.read_bytes()
    call("export_image_sequence", output_directory=str(existing), error=True, **base)
    assert list(existing.iterdir()) == [sentinel] and sentinel.read_bytes() == unchanged
    for changes in ({"end_frame": 2}, {"width": 0}, {"renderer": "invalid"}, {"fps": 241},
                    {"camera_save_id": "missing"}, {"remove_background": "yes"}):
        target = root / "invalid"
        call("export_image_sequence", output_directory=str(target), error=True, **dict(base, **changes))
        assert not target.exists()
    video_png = root / "unsupported" / "frame.png"
    call("export_video", output_path=str(video_png), error=True)
    assert not video_png.parent.exists()
    restored()

    target = root / "frames"
    started = call("export_image_sequence", output_directory=str(target), **base)
    assert started["started"] and started["type"] == "image_sequence" and started["total_frames"] == 3
    assert Path(started["output_directory"]).resolve() == target.resolve()
    assert started["filename_pattern"] == "frame_%01d.png"
    status = terminal(started["job_id"])
    assert status["state"] == "succeeded" and status["frames_done"] == status["total_frames"] == 3, status
    assert status["camera_save_id"] == camera
    names = ["frame_1.png", "frame_2.png", "frame_3.png"]
    assert sorted(p.name for p in target.iterdir()) == names
    actual = [png(target / name) for name in names]
    assert actual == references, "native sequence PNGs differ from explicit frame renders"
    restored()
    for name, content in zip(names, actual):
        assert (target / name).read_bytes() == content
    call("export_image_sequence", output_directory=str(target), error=True, **base)
    assert [png(target / name) for name in names] == actual
    print("native PNG sequence exact interval, dimensions, alpha, camera and individual frame bytes verified", flush=True)

    cancel = root / "cancelled"
    long = call("export_image_sequence", output_directory=str(cancel), **dict(base, start_frame=0, end_frame=1000))
    job = long["job_id"]
    running = wait(lambda: (q if (q := export_status(job))["state"] == "running" and q["frames_done"] >= 1 else None))
    first = cancel / "frame_0001.png"
    first_bytes = png(first)
    call("cancel_export", job_id=job)
    status = terminal(job)
    assert status["state"] == "cancelled" and 1 <= status["frames_done"] < status["total_frames"], status
    files = sorted(p for p in cancel.iterdir() if p.is_file())
    assert len(files) == status["frames_done"] and png(first) == first_bytes
    assert all(png(path) for path in files)
    assert not [p for p in cancel.iterdir() if p.is_dir()]
    restored()
    call("export_image_sequence", output_directory=str(cancel), error=True, **base)
    assert png(first) == first_bytes and len(list(cancel.iterdir())) == len(files)

    collision = root / "collision"
    started = call("export_image_sequence", output_directory=str(collision), **dict(base, start_frame=0, end_frame=120))
    first = collision / "frame_001.png"
    wait(lambda: first.is_file())
    first_bytes = png(first)
    occupied = collision / "frame_120.png"
    with occupied.open("xb") as handle:
        handle.write(unchanged)
    status = terminal(started["job_id"])
    assert status["state"] == "failed" and status["frames_done"] == 119, status
    assert occupied.read_bytes() == unchanged and png(first) == first_bytes
    assert len(list(collision.glob("frame_*.png"))) == 120
    restored()
    assert project.read_bytes() == source and sentinel.read_bytes() == unchanged
    print("native PNG sequence cancellation and late occupied frame retained all prior outputs without overwriting", flush=True)
