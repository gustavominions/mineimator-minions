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
    return result if error else json.loads(result["content"][0]["text"])

def terminal_snapshot(job, cube):
    global rid
    calls = [("get_export_status", {"job_id": job}), ("get_app_state", {}),
             ("get_timeline", {"save_id": cube})]
    requests = []
    for name, arguments in calls:
        rid += 1
        requests.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                         "params": {"name": name, "arguments": arguments}})
    req = urllib.request.Request(url, json.dumps(requests).encode(),
                                 headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        replies = json.load(response)
    by_id = {reply["id"]: reply for reply in replies}
    assert len(by_id) == len(replies) == len(requests), replies
    result = []
    for request in requests:
        reply = by_id[request["id"]]
        assert "error" not in reply and not reply["result"].get("isError", False), reply
        result.append(json.loads(reply["result"]["content"][0]["text"]))
    return result


def check_restored(app, timeline):
    assert app["timeline_marker"] == 4, app
    assert len(timeline["world_pos"]) == 3
    assert all(abs(a-b) < 1e-6 for a,b in zip(timeline["world_pos"], (8,0,0))), timeline
    assert abs(timeline["values"]["POS_X"] - 8) < 1e-6, timeline


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-export-") as tmp:
    output = Path(tmp) / "scene.mp4"
    call("project_action", action="new", name="export-test", folder=tmp)
    camera = call("create_object", type="camera", name="export camera")["save_id"]
    other_camera = call("create_object", type="camera", name="cancel camera")["save_id"]
    cube = call("create_object", type="cube", name="export cube")["save_id"]
    call("add_keyframe", save_id=cube, frame=0, values={"POS_X": 0, "TRANSITION": "linear"})
    call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 20})
    call("set_playback", marker=4)
    check_restored(call("get_app_state"), call("get_timeline", save_id=cube))
    before = call("get_app_state")
    previous_camera = before["active_camera_save_id"]
    cancel_camera = other_camera if previous_camera == camera else camera
    partial = Path(tmp) / "cancelled.mp4"
    started = call("export_video", output_path=str(partial), width=96, height=64,
                   renderer="quick", fps=30, start_frame=0, end_frame=before["project_tempo"] * 60,
                   camera_save_id=cancel_camera, include_audio=False)
    cancel_job = started["job_id"]
    assert call("get_export_status", job_id=cancel_job)["state"] in ("starting", "running")
    snapshot = call("get_timelines", save_ids=[camera, other_camera], include_keyframes=False)
    assert snapshot["count"] == 2 and [item["save_id"] for item in snapshot["timelines"]] == [camera, other_camera]
    call("cancel_export", job_id="0", error=True)
    requested = call("cancel_export", job_id=cancel_job)
    assert requested["cancel_requested"] and requested["state"] in ("starting", "running"), requested
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        cancelled, after_cancel, cancel_pose = terminal_snapshot(cancel_job, cube)
        if cancelled["state"] not in ("starting", "running"):
            break
        time.sleep(0.1)
    else:
        raise AssertionError("cancelled export did not finalize")
    assert cancelled["state"] == "cancelled" and not cancelled["success"], cancelled
    assert cancelled["cancel_requested"] and cancelled["frames_done"] < cancelled["total_frames"], cancelled
    assert call("cancel_export", job_id=cancel_job) == cancelled
    check_restored(after_cancel, cancel_pose)
    assert after_cancel["export"] == cancelled and after_cancel["window_state"] != "export_movie"
    assert after_cancel["active_camera_save_id"] == previous_camera
    assert after_cancel["timeline_marker"] == before["timeline_marker"]
    assert after_cancel["project_video_width"] == before["project_video_width"]
    assert after_cancel["project_video_height"] == before["project_video_height"]
    print("async export cancellation and editor cleanup verified")
    fps = 7
    end = 15
    expected = max(1, math.ceil(end / before["project_tempo"] * fps))
    start = call("export_video", output_path=str(output), width=96, height=64,
                 renderer="quick", fps=fps, start_frame=0, end_frame=end,
                 include_audio=False)
    assert start["total_frames"] == expected
    job = start["job_id"]
    assert job != cancel_job
    call("cancel_export", job_id=cancel_job, error=True)
    previous = 0
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        status, after, pose = terminal_snapshot(job, cube)
        assert previous <= status["frames_done"] <= expected, status
        previous = status["frames_done"]
        if status["state"] not in ("starting", "running"):
            break
        time.sleep(0.25)
    else:
        raise AssertionError("export did not finish")
    assert status["state"] == "succeeded" and status["success"], status
    call("cancel_export", job_id=job, error=True)
    assert status["frames_done"] == status["total_frames"] == expected
    assert output.is_file() and output.stat().st_size > 16
    with output.open("rb") as file:
        assert file.read(16)[4:8] == b"ftyp"
    check_restored(after, pose)
    assert after["export"] == status
    assert after["window_state"] != "export_movie"
    assert after["active_camera_save_id"] == previous_camera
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
