import argparse
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import urllib.request


parser = argparse.ArgumentParser(description="durable render queue restart regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--fixture-root", required=True, type=Path)
parser.add_argument("--phase", required=True, choices=("prepare", "verify", "corrupt"))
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


def wait(predicate, timeout=180):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.05)
    raise AssertionError("durable render queue did not reach expected state")


def jobs(state):
    return {entry["job_id"]: entry for entry in state["jobs"]}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


root = opts.fixture_root.resolve()
root.mkdir(parents=True, exist_ok=True)
manifest = root / "render-queue.json"
metadata = root / "restart-fixture.json"
assert Path(status()["manifest_path"]).resolve() == manifest

if opts.phase == "corrupt":
    original = manifest.read_bytes()
    state = status()
    assert not state["persistent"] and state["persistence_error"], state
    call("render_queue_control", action="clear", error=True)
    assert manifest.read_bytes() == original
    print("malformed queue manifest retained; editing blocked")
elif opts.phase == "prepare":
    assert status()["persistent"] and not status()["jobs"]
    assert call("get_app_state")["assets_ready"]
    call("project_action", action="new", name="restart-queue", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="restart camera")["save_id"]
    call("create_object", type="cube", name="restart cube")
    call("camera_look_at", save_id=camera, pos=[0, -180, 50], target=[0, 0, 20])
    project = Path(call("project_action", action="save")["path"])
    source = digest(project)
    tempo = call("get_app_state")["project_tempo"]

    def options(name, end=12, fps=10):
        return {"output_path": str(root / name), "camera_save_id": camera,
                "width": 96, "height": 64, "renderer": "quick", "fps": fps,
                "start_frame": 0, "end_frame": end, "include_audio": False}

    completed = call("render_queue_add", jobs=[options("completed.mp4")])["jobs"][0]["job_id"]
    control("start")
    completed_path = root / "completed.mp4"
    wait(lambda: completed_path.is_file())
    wait(lambda: jobs(status())[completed]["state"] == "succeeded")
    completed_sha = digest(completed_path)

    queued = call("render_queue_add", jobs=[
        options("cancelled.mp4"), options("interrupted.mp4", end=tempo*20, fps=30),
        options("pending.mp4")])
    cancelled, interrupted, pending = [entry["job_id"] for entry in queued["jobs"] if entry["job_id"] != completed]
    control("cancel", job_id=cancelled)
    call("project_action", action="new", name="restart-second", folder=str(root / "second-project"))
    second_camera = call("create_object", type="camera", name="second camera")["save_id"]
    second_cube = call("create_object", type="cube", name="second red cube",
                       values={"SCA_X": 6, "SCA_Y": 6, "SCA_Z": 6, "RGB_MUL": "#FF0000"})["save_id"]
    call("camera_look_at", save_id=second_camera, pos=[0, -180, 50], target=[0, 0, 20])
    second_project = Path(call("project_action", action="save")["path"])
    second_sha = digest(second_project)
    second_path = root / "second.mp4"
    wrong = dict(options("wrong-project.mp4"), project_path=str(project), camera_save_id=second_camera)
    before = status()["jobs"]
    call("render_queue_add", jobs=[wrong], error=True)
    assert status()["jobs"] == before and not (root / "wrong-project.mp4").exists()
    second_options = dict(options("second.mp4"), project_path=str(second_project), camera_save_id=second_camera)
    second = call("render_queue_add", jobs=[second_options])["jobs"][-1]["job_id"]
    assert Path(jobs(status())[second]["project_path"]).resolve() == second_project.resolve()
    assert not second_path.exists()
    assert call("project_action", action="open", path=str(project))["loaded"]
    wait(lambda: (app if (app := call("get_app_state"))["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve() == project.resolve() else None))
    control("start")
    running = wait(lambda: (q if (q := status()).get("active_job_id") == interrupted else None))
    entry = jobs(running)[interrupted]
    assert entry["state"] == "running" and entry["attempts"] == 1
    assert entry["temporary_path"] and not (root / "interrupted.mp4").exists()
    on_disk = json.loads(manifest.read_text(encoding="utf-8"))
    written = {entry["id"]: entry for entry in on_disk["jobs"]}
    assert written[interrupted]["state"] == "running" and written[interrupted]["temporary_path"] == entry["temporary_path"]
    metadata.write_text(json.dumps({
        "project": str(project), "project_sha": source, "completed_sha": completed_sha,
        "completed": completed, "cancelled": cancelled, "interrupted": interrupted, "pending": pending,
        "temporary": entry["temporary_path"], "second": second,
        "second_project": str(second_project), "second_sha": second_sha,
        "second_cube": second_cube,
    }), encoding="utf-8")
    assert digest(project) == source and digest(second_project) == second_sha
    print("durable queue has completed, cancelled, pending and active persisted job across two projects; stop disposable editor now", flush=True)
else:
    info = json.loads(metadata.read_text(encoding="utf-8"))
    completed_path = root / "completed.mp4"
    interrupted_path = root / "interrupted.mp4"
    pending_path = root / "pending.mp4"
    cancelled_path = root / "cancelled.mp4"
    project = Path(info["project"])
    temporary = Path(info["temporary"])
    second_project = Path(info["second_project"])
    second_path = root / "second.mp4"
    initial = status()
    restored = jobs(initial)
    assert initial["persistent"] and not initial["session_only"] and initial["state"] == "paused", initial
    assert initial.get("active_job_id") is None
    assert restored[info["completed"]]["state"] == "succeeded"
    assert restored[info["cancelled"]]["state"] == "cancelled"
    interrupted = restored[info["interrupted"]]
    assert interrupted["state"] == "failed" and interrupted["attempts"] == 1, interrupted
    assert "interrupted" in interrupted["error"] and Path(interrupted["temporary_path"]).resolve() == temporary.resolve(), interrupted
    assert restored[info["pending"]]["state"] == "pending"
    assert restored[info["second"]]["state"] == "pending"
    assert initial["project_switch_mode"] == "manual"
    assert Path(restored[info["second"]]["project_path"]).resolve() == second_project.resolve()
    assert digest(second_project) == info["second_sha"] and not second_path.exists()
    assert digest(completed_path) == info["completed_sha"]
    assert not interrupted_path.exists() and not pending_path.exists() and not cancelled_path.exists()
    partial_sha = digest(temporary) if temporary.is_file() else None
    time.sleep(0.5)
    assert status()["state"] == "paused" and not interrupted_path.exists() and not pending_path.exists()
    assert call("get_app_state")["assets_ready"]
    call("project_action", action="new", name="restart-unrelated", folder=str(root / "unrelated"))
    call("project_action", action="save")
    control("resume")
    paused = wait(lambda: (q if (q := status())["state"] == "paused" else None))
    assert "project" in paused["pause_reason"] and not pending_path.exists(), paused
    assert call("project_action", action="open", path=str(project))["loaded"]
    wait(lambda: (app if (app := call("get_app_state"))["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve() == project.resolve() else None))
    assert digest(project) == info["project_sha"]
    control("retry", job_id=info["interrupted"])
    control("resume")
    wait(lambda: interrupted_path.is_file() and pending_path.is_file())
    paused = wait(lambda: (q if (q := status())["state"] == "paused" else None))
    assert Path(paused["next_project_path"]).resolve() == second_project.resolve()
    assert jobs(paused)[info["second"]]["state"] == "pending" and not second_path.exists()
    assert Path(call("get_app_state")["project_file"]).resolve() == project.resolve()
    assert digest(project) == info["project_sha"] and digest(second_project) == info["second_sha"]
    assert call("project_action", action="open", path=str(second_project))["loaded"]
    wait(lambda: (app if (app := call("get_app_state"))["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve() == second_project.resolve() else None))
    call("set_timeline_values", save_id=info["second_cube"], values={"POS_X": 7})
    assert call("get_app_state")["project_changed"]
    control("resume")
    dirty = wait(lambda: (q if (q := status())["state"] == "paused" else None))
    assert jobs(dirty)[info["second"]]["state"] == "pending" and not second_path.exists()
    assert call("get_app_state")["project_changed"] and digest(second_project) == info["second_sha"]
    assert call("project_action", action="open", path=str(second_project))["loaded"]
    wait(lambda: (app if (app := call("get_app_state"))["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve() == second_project.resolve() else None))
    control("resume")
    wait(lambda: second_path.is_file())
    final = wait(lambda: (q if (q := status())["state"] == "finished" else None))
    entries = jobs(final)
    assert entries[info["second"]]["state"] == "succeeded"
    assert entries[info["second"]]["attempts"] == 1
    assert digest(second_project) == info["second_sha"] and digest(project) == info["project_sha"]
    assert Path(call("get_app_state")["project_file"]).resolve() == second_project.resolve()
    ffmpeg = shutil.which("ffmpeg")
    assert ffmpeg
    def first_frame(path):
        frame = subprocess.check_output([ffmpeg, "-v", "error", "-i", str(path), "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"])
        assert len(frame) == 96 * 64 * 3
        return frame
    a, b = first_frame(completed_path), first_frame(second_path)
    assert sum(abs(x-y) for x, y in zip(a, b)) / len(a) > 2

    assert entries[info["completed"]]["state"] == "succeeded" and digest(completed_path) == info["completed_sha"]
    retried = entries[info["interrupted"]]
    assert retried["state"] == "succeeded" and retried["attempts"] == 2, retried
    assert temporary.resolve() in {Path(path).resolve() for path in retried["retained_temporary_paths"]}, retried
    if partial_sha is not None:
        assert digest(temporary) == partial_sha
    assert entries[info["pending"]]["state"] == "succeeded"
    assert entries[info["cancelled"]]["state"] == "cancelled" and not cancelled_path.exists()
    assert digest(project) == info["project_sha"]
    control("clear")
    assert not status()["jobs"] and not json.loads(manifest.read_text(encoding="utf-8"))["jobs"]
    assert all(path.is_file() for path in (completed_path, interrupted_path, pending_path, second_path))
    if partial_sha is not None:
        assert digest(temporary) == partial_sha
    print("durable queue restored paused, required project snapshot, retried interrupted job from start, and retained all prior files")
    print("durable queue restored mixed project snapshots, paused for explicit project opens, refused dirty scene, and rendered distinct scenes")
