import argparse
import base64
import hashlib
import io
import json
from pathlib import Path
import statistics
import tempfile
import time
import urllib.request

from PIL import Image

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def call(name, /, raw=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(
        url, json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                         "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])


def wait_idle():
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        if call("render_queue_status")["editor_idle"]:
            return
        time.sleep(.02)
    raise AssertionError("editor did not return to idle")


def rgba(data):
    with Image.open(io.BytesIO(data)) as image:
        assert image.format == "PNG" and image.size == (1920, 1080)
        return image.convert("RGBA").tobytes()


def digest(data):
    return hashlib.sha256(data).hexdigest()


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-native-compression-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="compression-benchmark", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="bench camera")["save_id"]
    for i in range(128):
        call("create_object", type="cube", name=f"cube {i}", values={
            "POS_X": ((i % 8) - 3.5) * 22,
            "POS_Y": (i // 8) * 22,
            "POS_Z": 8,
            "RGB_MUL": ("#C04040", "#4080C0", "#40A060")[i % 3],
        })
    hero = call("create_object", type="cube", name="moving hero", values={
        "POS_X": -48, "POS_Y": 140, "POS_Z": 44,
        "SCA_X": 2, "SCA_Y": 2, "SCA_Z": 2, "RGB_MUL": "#FFBA20"})["save_id"]
    call("add_keyframe", save_id=hero, frame=0, values={"POS_X": -48, "TRANSITION": "linear"})
    call("add_keyframe", save_id=hero, frame=2, values={"POS_X": 48})
    call("add_keyframe", save_id=hero, frame=4, values={"POS_X": 48})
    call("camera_look_at", save_id=camera, pos=[0, -270, 180], target=[0, 165, 10])
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=0, tempo=24, playing=False)
    project = Path(call("project_action", action="save")["path"])
    source = project.read_bytes()
    wait_idle()
    original = call("get_app_state")

    def restored():
        wait_idle()
        state = call("get_app_state")
        for k in ("active_camera_save_id", "project_changed", "project_video_width",
                  "project_video_height", "timeline_marker", "project_tempo"):
            assert state[k] == original[k], (k, state[k], original[k])
        assert project.read_bytes() == source

    for renderer in ("quick", "standard"):
        reference = []
        for frame in range(3):
            result = call("render_camera_frame", raw=True, camera_save_id=camera,
                          renderer=renderer, frame=frame, width=1920, height=1080, remove_background=True)
            data = base64.b64decode(result["content"][1]["data"], validate=True)
            reference.append(data)
        expected = [rgba(data) for data in reference]
        assert len(set(map(digest, expected))) == 3, "animated hero did not change rendered pixels"
        assert any(0 in raw[3::4] and 255 in raw[3::4] for raw in expected), "alpha content absent"
        restored()
        hashes = {}
        index = 0

        def export(level):
            global index
            index += 1
            destination = root / f"{renderer}-{index}"
            args = dict(camera_save_id=camera, renderer=renderer, width=1920, height=1080,
                        fps=24, start_frame=0, end_frame=3, remove_background=True,
                        output_directory=str(destination))
            if level is not None:
                args["png_compression"] = level
            start = time.perf_counter()
            job = call("export_image_sequence", **args)
            assert job["started"] and job["total_frames"] == 3, job
            deadline = time.monotonic() + 180
            while time.monotonic() < deadline:
                state = call("get_export_status", job_id=job["job_id"])
                if state["state"] not in ("starting", "running"):
                    break
                time.sleep(.02)
            else:
                raise AssertionError("sequence export timed out")
            elapsed = (time.perf_counter() - start) * 1000
            assert state["state"] == "succeeded" and state["frames_done"] == state["total_frames"] == 3, state
            assert state["plan"]["png_compression"] == level, state
            paths = sorted(destination.glob("*.png"))
            assert [p.name for p in paths] == ["frame_1.png", "frame_2.png", "frame_3.png"], paths
            data = [p.read_bytes() for p in paths]
            assert [rgba(d) for d in data] == expected, (renderer, level)
            if level is None:
                assert data == reference, "default encoding differs from preview bytes"
            ids = list(map(digest, data))
            if level in hashes:
                assert hashes[level] == ids, (renderer, level)
            else:
                hashes[level] = ids
            restored()
            return {"elapsed_ms": elapsed, "bytes": sum(map(len, data)), "png_sha256": ids}

        export(None)
        for level in (0, 1, 3, 9):
            a, b = [], []
            for choice in (None, level, level, None):
                (a if choice is None else b).append(export(choice))
            report = {
                "renderer": renderer, "level": level, "resolution": "1920x1080",
                "frames_per_job": 3, "order": ["default", level, level, "default"],
                "default_ms": statistics.median(x["elapsed_ms"] for x in a),
                "explicit_ms": statistics.median(x["elapsed_ms"] for x in b),
                "default_bytes": a[0]["bytes"], "explicit_bytes": b[0]["bytes"],
                "default_samples": a, "explicit_samples": b,
                "rgba_sha256": list(map(digest, expected)),
            }
            print("native png compression benchmark", json.dumps(report), flush=True)
        assert hashes[0] != hashes[9], "compression levels did not alter bytes"
print("native 1080p PNG compression benchmark preserved exact pixels and default PNG bytes", flush=True)
