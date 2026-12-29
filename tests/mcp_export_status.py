import argparse
import json
import math
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import urllib.request


parser = argparse.ArgumentParser(description="export lifecycle regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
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
    return json.loads(result["content"][0]["text"])


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-export-") as tmp:
    output = Path(tmp) / "scene.mp4"
    call("project_action", action="new", name="export-test", folder=tmp)
    camera = call("create_object", type="camera", name="export camera")["save_id"]
    call("create_object", type="cube", name="export cube")
    before = call("get_app_state")
    fps = 7
    end = 15
    expected = max(1, math.ceil(end / before["project_tempo"] * fps))
    start = call("export_video", output_path=str(output), width=96, height=64,
                 renderer="quick", fps=fps, start_frame=0, end_frame=end,
                 camera_save_id=camera, include_audio=False)
    assert start["total_frames"] == expected
    job = start["job_id"]
    previous = 0
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        status = call("get_export_status", job_id=job)
        assert previous <= status["frames_done"] <= expected, status
        previous = status["frames_done"]
        if status["state"] not in ("starting", "running"):
            break
        time.sleep(0.25)
    else:
        raise AssertionError("export did not finish")
    assert status["state"] == "succeeded" and status["success"], status
    assert status["frames_done"] == status["total_frames"] == expected
    assert output.is_file() and output.stat().st_size > 16
    with output.open("rb") as file:
        assert file.read(16)[4:8] == b"ftyp"
    after = call("get_app_state")
    assert after["export"] == status
    assert after["window_state"] != "export_movie"
    assert after["project_video_width"] == before["project_video_width"]
    assert after["project_video_height"] == before["project_video_height"]
    if ffprobe := shutil.which("ffprobe"):
        probe = subprocess.check_output([
            ffprobe, "-v", "error", "-select_streams", "v:0", "-count_frames",
            "-show_entries", "stream=nb_read_frames,r_frame_rate,width,height",
            "-of", "json", str(output),
        ])
        stream = json.loads(probe)["streams"][0]
        assert int(stream["nb_read_frames"]) == expected, stream
        assert stream["r_frame_rate"] == f"{fps}/1", stream
        assert (stream["width"], stream["height"]) == (96, 64), stream
    print("async export status and output verified")
