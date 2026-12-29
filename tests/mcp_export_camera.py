import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import urllib.request


parser = argparse.ArgumentParser(description="fixed-camera video regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
ffmpeg = shutil.which("ffmpeg")
assert ffmpeg, "ffmpeg is required to compare the video frames"


def call(name, /, *, raw=False, **args):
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
    assert not result.get("isError", False), (name, args, result)
    if raw:
        return result
    return json.loads(result["content"][0]["text"])


def rgb(path):
    frame = subprocess.check_output([
        ffmpeg, "-v", "error", "-i", str(path), "-frames:v", "1",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "-",
    ])
    assert len(frame) == 96 * 64 * 3, len(frame)
    return frame


def difference(a, b):
    return sum(abs(x-y) for x, y in zip(a, b)) / len(a)


def export(path, previous_camera, **kwargs):
    start = call("export_video", output_path=str(path), width=96, height=64,
                 renderer="quick", fps=10, start_frame=0, end_frame=15, **kwargs)
    job = start["job_id"]
    expected = kwargs.get("camera_save_id")
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        app = call("get_app_state")
        status = call("get_export_status", job_id=job)
        if status["state"] not in ("starting", "running"):
            break
        if app["export"].get("state") == "running" and expected:
            assert app["active_camera_save_id"] == expected, app
        time.sleep(0.2)
    else:
        raise AssertionError("export did not finish")
    assert status["state"] == "succeeded" and status["frames_done"] == status["total_frames"], status
    assert status.get("camera_save_id") == expected, status
    assert call("get_app_state")["active_camera_save_id"] == previous_camera
    return rgb(path)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-camera-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="camera-test", folder=tmp)
    cam_a = call("create_object", type="camera", name="camera-a")["save_id"]
    cam_b = call("create_object", type="camera", name="camera-b")["save_id"]
    call("create_object", type="cube", name="large-red-cube",
         values={"SCA_X": 6, "SCA_Y": 6, "SCA_Z": 6, "RGB_MUL": "#FF0000"})
    call("camera_look_at", save_id=cam_a, pos=[0, -180, 50], target=[0, 0, 20])
    call("camera_look_at", save_id=cam_b, pos=[0, 180, 50], target=[0, 360, 20])
    call("set_playback", marker=0)

    previous = call("get_app_state")["active_camera_save_id"]
    assert previous in (cam_a, cam_b)
    other = cam_b if previous == cam_a else cam_a
    references = {}
    for cam in (cam_a, cam_b):
        path = root / f"{cam}.png"
        call("render_camera_frame", camera_save_id=cam, frame=0, renderer="quick",
             width=96, height=64, save_path=str(path), raw=True)
        references[cam] = rgb(path)
    separation = difference(references[cam_a], references[cam_b])
    assert separation > 2, "reference camera views are too similar"
    assert call("get_app_state")["active_camera_save_id"] == previous

    forced = export(root / "forced.mp4", previous, camera_save_id=other)
    assert difference(forced, references[other]) < difference(forced, references[previous]), "wrong forced camera"
    default = export(root / "default.mp4", previous)
    assert difference(default, references[previous]) < difference(default, references[other]), "default camera not restored"
    print("forced camera and default camera video frames verified")
