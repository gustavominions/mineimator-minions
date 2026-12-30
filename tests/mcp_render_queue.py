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

def status():
    return call("render_queue_status")


def control(action, **kwargs):
    return call("render_queue_control", action=action, **kwargs)


def wait(predicate, timeout=120):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.05)
    raise AssertionError("render queue did not reach expected state")


def jobs_by_id(state):
    return {job["job_id"]: job for job in state["jobs"]}


ffmpeg = shutil.which("ffmpeg")
assert ffmpeg, "ffmpeg is required to compare camera frames"


def rgb(path):
    frame = subprocess.check_output([
        ffmpeg, "-v", "error", "-i", str(path), "-frames:v", "1",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "-",
    ])
    assert len(frame) == 96 * 64 * 3
    return frame


def difference(a, b):
    return sum(abs(x-y) for x, y in zip(a, b)) / len(a)


def check_video(path, expected, fps):
    assert path.is_file() and path.stat().st_size > 16
    assert path.read_bytes()[4:8] == b"ftyp"
    if ffprobe := shutil.which("ffprobe"):
        stream = json.loads(subprocess.check_output([
            ffprobe, "-v", "error", "-select_streams", "v:0", "-count_frames",
            "-show_entries", "stream=nb_read_frames,r_frame_rate,width,height",
            "-of", "json", str(path),
        ]))["streams"][0]
        assert int(stream["nb_read_frames"]) == expected, stream
        assert stream["r_frame_rate"] == f"{fps}/1", stream
        assert (stream["width"], stream["height"]) == (96, 64), stream


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-render-queue-") as tmp:
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="queue-test", folder=str(project))
    cam_a = call("create_object", type="camera", name="camera-a")["save_id"]
    cam_b = call("create_object", type="camera", name="camera-b")["save_id"]
    cube = call("create_object", type="cube", name="large-red-cube",
                values={"SCA_X": 6, "SCA_Y": 6, "SCA_Z": 6, "RGB_MUL": "#FF0000"})["save_id"]
    call("camera_look_at", save_id=cam_a, pos=[0, -180, 50], target=[0, 0, 20])
    call("camera_look_at", save_id=cam_b, pos=[0, 180, 50], target=[0, 360, 20])
    call("set_playback", marker=0)
    references = {}
    for cam in (cam_a, cam_b):
        path = root / f"{cam}.png"
        call("render_camera_frame", camera_save_id=cam, frame=0, renderer="quick",
             width=96, height=64, save_path=str(path))
        references[cam] = rgb(path)
    assert difference(references[cam_a], references[cam_b]) > 2
    saved = Path(call("project_action", action="save")["path"])

    def wait_editor_idle():
        def idle():
            app = call("get_app_state")
            if (app["render_queue"]["editor_idle"] and not app["project_changed"] and
                    Path(app["project_file"]).resolve() == saved.resolve()):
                return app
        return wait(idle)

    wait_editor_idle()
    source = saved.read_bytes()
    before = call("get_app_state")
    assert not before["project_changed"]
    previous = before["active_camera_save_id"]
    tempo = before["project_tempo"]

    def options(path, cam, end=15, fps=10):
        return {"output_path": str(path), "camera_save_id": cam, "width": 96, "height": 64,
                "renderer": "quick", "fps": fps, "start_frame": 0, "end_frame": end,
                "include_audio": False}

    def output_for(job):
        return Path(job["output_path"])

    def check_restored():
        app = call("get_app_state")
        assert app["window_state"] != "export_movie" and app["active_camera_save_id"] == previous, app
        assert app["timeline_marker"] == before["timeline_marker"]
        assert app["project_file"] == before["project_file"] and saved.read_bytes() == source
        assert app["project_video_width"] == before["project_video_width"]
        assert app["project_video_height"] == before["project_video_height"]

    assert status()["persistent"] and not status()["session_only"] and not status()["jobs"]
    existing = root / "existing.mp4"
    existing.write_bytes(b"unrelated disposable file")
    untouched = existing.read_bytes()
    first, second = root / "first.mp4", root / "second.mp4"
    call("render_queue_add", jobs=[options(first, cam_a), options(existing, cam_b)], error=True)
    assert not status()["jobs"] and existing.read_bytes() == untouched
    call("render_queue_add", jobs=[options(first, cam_a), options(first, cam_b)], error=True)
    call("render_queue_add", jobs=[options(first, "missing-camera")], error=True)
    assert not status()["jobs"]
    queued = call("render_queue_add", jobs=[options(first, cam_a), options(second, cam_b)])
    assert queued["state"] == "paused" and all(j["state"] == "pending" for j in queued["jobs"])
    assert not first.exists() and not second.exists()
    manifest = Path(queued["manifest_path"])
    original_manifest = manifest.read_bytes()
    first_id, second_id = (job["job_id"] for job in queued["jobs"])
    control("move", job_id=first_id, direction="up", error=True)
    control("move", job_id=second_id, direction="sideways", error=True)
    control("move", job_id="missing-job", direction="up", error=True)
    assert manifest.read_bytes() == original_manifest and status()["jobs"] == queued["jobs"]
    reverse = control("move", job_id=first_id, direction="down")
    assert reverse["jobs"] == list(reversed(queued["jobs"]))
    same = control("move", job_id=first_id, direction="up")
    assert same["jobs"] == queued["jobs"]
    assert manifest.read_bytes() == original_manifest and existing.read_bytes() == untouched
    assert not first.exists() and not second.exists()
    drop_a, drop_b = root / "drop-a.mp4", root / "drop-b.mp4"
    added = call("render_queue_add", jobs=[options(drop_a, cam_a), options(drop_b, cam_b)])
    drop_ids = [job["job_id"] for job in added["jobs"][-2:]]
    drop_a.write_bytes(b"keep unrelated file")
    before_edit = manifest.read_bytes()
    for bad in ([first_id], [first_id, second_id, *drop_ids[:1], first_id],
                [first_id, second_id, *drop_ids[:1], "missing"]):
        control("reorder", job_ids=bad, error=True)
        assert status()["jobs"] == added["jobs"] and manifest.read_bytes() == before_edit
    swapped = control("reorder", job_ids=[drop_ids[1], second_id, drop_ids[0], first_id])
    assert [job["job_id"] for job in swapped["jobs"]] == [drop_ids[1], second_id, drop_ids[0], first_id]
    assert jobs_by_id(swapped) == jobs_by_id(added)
    swapped_bytes = manifest.read_bytes()
    assert control("reorder", job_ids=[drop_ids[1], second_id, drop_ids[0], first_id]) == swapped
    assert manifest.read_bytes() == swapped_bytes
    for bad in ([drop_ids[0], "missing"], [drop_ids[0], drop_ids[0]], []):
        control("remove", job_ids=bad, error=True)
        assert status()["jobs"] == swapped["jobs"] and manifest.read_bytes() == swapped_bytes
    removed = control("remove", job_ids=drop_ids)
    assert [job["job_id"] for job in removed["jobs"]] == [second_id, first_id]
    assert drop_a.read_bytes() == b"keep unrelated file" and not drop_b.exists()
    assert json.loads(manifest.read_bytes())["next_id"] == json.loads(before_edit)["next_id"]
    restored = control("reorder", job_ids=[first_id, second_id])
    assert restored["jobs"] == queued["jobs"]
    control("start")
    wait(lambda: first.is_file() and second.is_file())  # no MCP status polling advances the queue
    finished = wait(lambda: (q if (q := status())["state"] == "finished" else None))
    assert [job["state"] for job in finished["jobs"]] == ["succeeded", "succeeded"], finished
    for job, cam in zip(finished["jobs"], (cam_a, cam_b)):
        assert job["frames_done"] == job["total_frames"] == max(1, math.ceil(15 / tempo * 10))
        check_video(output_for(job), job["total_frames"], 10)
        actual = rgb(output_for(job))
        other = cam_b if cam == cam_a else cam_a
        assert difference(actual, references[cam]) < difference(actual, references[other])
    check_restored()
    print("render queue advanced without polling and both native camera outputs verified")
    output_bytes = [path.read_bytes() for path in (first, second)]
    manifest_before = json.loads(manifest.read_bytes())
    removed = control("remove", job_ids=[first_id, second_id])
    assert not removed["jobs"] and not json.loads(manifest.read_bytes())["jobs"]
    assert json.loads(manifest.read_bytes())["next_id"] == manifest_before["next_id"]
    assert [path.read_bytes() for path in (first, second)] == output_bytes
    assert drop_a.read_bytes() == b"keep unrelated file" and not drop_b.exists()
    check_restored()
    print("native queue batch reorder and selective record removal preserved immutable jobs and output files")

    control("clear")
    assert first.is_file() and second.is_file()
    wait_editor_idle()
    long_output, later_output = root / "retry.mp4", root / "later.mp4"
    queued = call("render_queue_add", jobs=[
        options(long_output, cam_a, end=tempo*10, fps=24), options(later_output, cam_b)])
    retry_id, later_id = (job["job_id"] for job in queued["jobs"])
    control("start")
    running = wait(lambda: (q if (q := status()).get("active_job_id") == retry_id else None))
    assert jobs_by_id(running)[retry_id]["state"] == "running"
    assert not long_output.exists() and not later_output.exists()
    paused = control("pause")
    assert paused["state"] == "pausing" and paused["active_job_id"] == retry_id
    call("set_timeline_values", save_id=cube, values={"POS_X": 9}, error=True)
    control("cancel", job_id=retry_id)
    cancelled = wait(lambda: (q if (q := status()).get("active_job_id") is None else None))
    states = jobs_by_id(cancelled)
    assert states[retry_id]["state"] == "cancelled" and states[later_id]["state"] == "pending", cancelled
    assert states[retry_id]["frames_done"] < states[retry_id]["total_frames"]
    assert not long_output.exists() and not later_output.exists()
    retained = Path(states[retry_id]["temporary_path"]) if states[retry_id].get("temporary_path") else None
    retained_bytes = retained.read_bytes() if retained and retained.is_file() else None
    check_restored()
    control("retry", job_id=retry_id)
    control("resume")
    wait(lambda: long_output.is_file() and later_output.is_file())
    final = wait(lambda: (q if (q := status())["state"] == "finished" else None))
    jobs = jobs_by_id(final)
    assert jobs[retry_id]["state"] == "succeeded" and jobs[retry_id]["attempts"] == 2, final
    assert jobs[later_id]["state"] == "succeeded" and jobs[later_id]["attempts"] == 1
    if retained:
        assert retained.resolve() in {Path(path).resolve() for path in jobs[retry_id]["retained_temporary_paths"]}
        if retained_bytes is not None:
            assert retained.read_bytes() == retained_bytes
    check_video(long_output, jobs[retry_id]["total_frames"], 24)
    check_video(later_output, jobs[later_id]["total_frames"], 10)
    check_restored()
    print("render queue pause, cancellation, retry from start and resume verified")

    control("clear")
    wait_editor_idle()
    race = root / "later-collision.mp4"
    queued = call("render_queue_add", jobs=[options(race, cam_a)])
    job_id = queued["jobs"][0]["job_id"]
    race.write_bytes(b"new unrelated disposable file")
    original_race = race.read_bytes()
    control("start")
    failed = wait(lambda: (q if jobs_by_id(q := status())[job_id]["state"] == "failed" else None))
    assert race.read_bytes() == original_race and failed["jobs"][0]["attempts"] == 0
    control("retry", job_id=job_id, error=True)
    race.unlink()
    control("retry", job_id=job_id)
    control("resume")
    wait(lambda: race.is_file())
    assert wait(lambda: (q if jobs_by_id(q := status())[job_id]["state"] == "succeeded" else None))
    check_restored()
    print("render queue preserves newly occupied destination and retries only after explicit cleanup")

    control("clear")
    wait_editor_idle()
    dirty_output = root / "dirty.mp4"
    queued = call("render_queue_add", jobs=[options(dirty_output, cam_b)])
    call("set_timeline_values", save_id=cube, values={"POS_X": 7})
    assert call("get_app_state")["project_changed"]
    control("start")
    stopped = wait(lambda: (q if (q := status())["state"] == "paused" else None))
    assert stopped["jobs"][0]["state"] == "pending" and "project" in stopped["pause_reason"]
    assert not dirty_output.exists() and saved.read_bytes() == source
    assert call("get_app_state")["project_changed"]
    control("clear")
    assert not status()["jobs"] and existing.read_bytes() == untouched
    assert {path.resolve() for path in root.glob(".mineimator-render-*")} <= ({retained.resolve()} if retained else set())
    print("render queue refuses changed scene without saving or replacing user data")
