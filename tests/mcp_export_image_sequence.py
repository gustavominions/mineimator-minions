import argparse
import base64
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import urllib.request


parser = argparse.ArgumentParser(description="native PNG sequence regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--save-failure-root", type=Path)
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


def first_json_difference(before, after, path="$"):
    if type(before) is not type(after):
        return {"path": path, "kind": "type", "before": type(before).__name__, "after": type(after).__name__}
    if isinstance(before, dict):
        for key in sorted(before.keys() | after.keys()):
            child = path + "[" + json.dumps(key) + "]"
            if key not in before or key not in after:
                return {"path": child, "kind": "added" if key not in before else "removed"}
            diff = first_json_difference(before[key], after[key], child)
            if diff is not None:
                return diff
        if list(before) != list(after):
            return {"path": path, "kind": "key order", "before": list(before), "after": list(after)}
    elif isinstance(before, list):
        for i, (a, b) in enumerate(zip(before, after)):
            diff = first_json_difference(a, b, f"{path}[{i}]")
            if diff is not None:
                return diff
        if len(before) != len(after):
            return {"path": path, "kind": "length", "before": len(before), "after": len(after)}
    elif before != after:
        return {"path": path, "kind": "value", "before": repr(before)[:240], "after": repr(after)[:240]}
    return None


def report_save_failure(result, before, after, read_error=None):
    import hashlib

    report = {"result": result, "read_error": read_error, "before_size": len(before),
              "before_sha256": hashlib.sha256(before).hexdigest()}
    if after is not None:
        report.update(after_size=len(after), after_sha256=hashlib.sha256(after).hexdigest())
        if before != after:
            offset = next((i for i, (a, b) in enumerate(zip(before, after)) if a != b),
                          min(len(before), len(after)))
            report.update(first_byte=offset, before_bytes=repr(before[max(0, offset-40):offset+40]),
                          after_bytes=repr(after[max(0, offset-40):offset+40]))
        try:
            report["json_diff"] = first_json_difference(json.loads(before), json.loads(after))
        except (ValueError, UnicodeError) as exc:
            report["json_error"] = str(exc)
    if opts.save_failure_root is not None:
        try:
            evidence = Path(tempfile.mkdtemp(prefix="png-save-failure-", dir=opts.save_failure_root))
            (evidence / "before.miproject").write_bytes(before)
            if after is not None:
                (evidence / "after.miproject").write_bytes(after)
            report["evidence"] = str(evidence)
            (evidence / "diagnostic.json").write_text(json.dumps(report, sort_keys=True), encoding="utf-8")
        except OSError as exc:
            report["evidence_error"] = str(exc)
    print("native PNG save failure " + json.dumps(report, sort_keys=True), flush=True)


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

    resumed = root / "resume-valid"
    resumed.mkdir()
    (resumed / names[0]).write_bytes(actual[0])
    (resumed / names[2]).write_bytes(actual[2])
    done = terminal(call("export_image_sequence", output_directory=str(resumed), resume_existing=True, **base)["job_id"])
    assert done["state"] == "succeeded" and done["frames_done"] == 3 and done["skipped_frames"] == 2, done
    assert [png(resumed / name) for name in names] == actual
    restored()

    wrong = call("render_camera_frame", raw=True, camera_save_id=camera, renderer="quick",
                 width=96, height=65, frame=2, remove_background=True)
    wrong_size = base64.b64decode(wrong["content"][1]["data"], validate=True)
    assert struct.unpack(">II",wrong_size[16:24]) == (96,65)
    broken = bytearray(actual[0])
    offset = 8
    while offset + 12 <= len(broken):
        length = int.from_bytes(broken[offset:offset+4], "big")
        if broken[offset+4:offset+8] == b"IDAT" and length:
            broken[offset+8] ^= 0xff
            break
        offset += 12 + length
    else:
        raise AssertionError("native PNG lacks IDAT")
    assert bytes(broken[:8]) == actual[0][:8] and bytes(broken[-12:]) == actual[0][-12:]
    for label, content in (("wrong-size",wrong_size),("bad-idat",bytes(broken))):
        rejected = root / label
        rejected.mkdir()
        occupied = rejected / names[0]
        occupied.write_bytes(content)
        done = terminal(call("export_image_sequence", output_directory=str(rejected), resume_existing=True, **base)["job_id"])
        assert done["state"] == "failed" and done["frames_done"] == 0 and done["skipped_frames"] == 0, done
        assert sorted(p.name for p in rejected.iterdir()) == [names[0]]
        assert occupied.read_bytes() == content
        restored()
    print("native PNG resume skipped exact matching frames and rejected wrong dimensions and corrupt IDAT without overwrite", flush=True)

    for invalid in (-1, 10, 1.5, "3", True, None):
        rejected = root / "invalid-compression"
        call("export_image_sequence", output_directory=str(rejected), png_compression=invalid, error=True, **base)
        assert not rejected.exists()
    video_compression = root / "invalid-video-compression" / "out.mp4"
    call("export_video", output_path=str(video_compression), png_compression=0, error=True)
    assert not video_compression.parent.exists()

    def rgba(path):
        data = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-frames:v", "1",
                               "-pix_fmt", "rgba", "-f", "rawvideo", "-"],
                              check=True, capture_output=True, timeout=60).stdout
        assert len(data) == 97 * 65 * 4
        return data

    expected_pixels = [rgba(target / name) for name in names]
    assert any(0 in pixels[3::4] and 255 in pixels[3::4] for pixels in expected_pixels)
    sizes = {}
    encoded = {}
    for level in (0, 1, 9):
        destination = root / f"compression-{level}"
        job = call("export_image_sequence", output_directory=str(destination), png_compression=level, **base)
        assert job["png_compression"] == job["plan"]["png_compression"] == level and job["total_frames"] == 3
        done = terminal(job["job_id"])
        assert done["state"] == "succeeded" and done["frames_done"] == 3 and done["png_compression"] == done["plan"]["png_compression"] == level
        assert sorted(p.name for p in destination.iterdir()) == names
        assert [rgba(destination / name) for name in names] == expected_pixels
        encoded[level] = [png(destination / name) for name in names]
        sizes[level] = sum(len(content) for content in encoded[level])
        restored()
    assert sizes[0] > sizes[9] and encoded[0] != encoded[9], sizes
    default = root / "compression-default"
    job = call("export_image_sequence", output_directory=str(default), **base)
    assert "png_compression" not in job and job["plan"]["png_compression"] is None
    done = terminal(job["job_id"])
    assert done["state"] == "succeeded" and done["frames_done"] == 3 and "png_compression" not in done and done["plan"]["png_compression"] is None
    assert [png(default / name) for name in names] == references
    restored()
    print("lossless PNG compression levels 0, 1 and 9 preserved every decoded RGBA pixel; default bytes exact", sizes, flush=True)

    cancel = root / "cancelled"
    long = call("export_image_sequence", output_directory=str(cancel), png_compression=1, **dict(base, start_frame=0, end_frame=1000))
    assert long["png_compression"] == long["plan"]["png_compression"] == 1
    job = long["job_id"]
    running = wait(lambda: (q if (q := export_status(job))["state"] == "running" and q["frames_done"] >= 1 else None))
    first = cancel / "frame_0001.png"
    first_bytes = png(first)
    call("cancel_export", job_id=job)
    status = terminal(job)
    assert status["state"] == "cancelled" and status["png_compression"] == status["plan"]["png_compression"] == 1 and 1 <= status["frames_done"] < status["total_frames"], status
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

    def realistic_reference(samples=None):
        options = dict(camera_save_id=camera, renderer="realistic", width=97, height=65,
                       frame=2, remove_background=True)
        if samples is not None:
            options["samples"] = samples
        result = call("render_camera_frame", raw=True, **options)
        meta = json.loads(result["content"][0]["text"])
        return meta["samples"], base64.b64decode(result["content"][1]["data"], validate=True)

    default_samples, default_image = realistic_reference()
    assert default_samples > 0
    for changes in ({"samples": 0}, {"samples": 257}, {"samples": 1.5}, {"samples": "2"},
                    {"samples": 2, "renderer": "quick"}, {"samples": 2, "renderer": "standard"}):
        invalid = root / "invalid-quality"
        options = dict(base, renderer="realistic")
        options.update(changes)
        call("export_image_sequence", output_directory=str(invalid), error=True, **options)
        assert not invalid.exists()
    invalid_video = root / "invalid-video-quality" / "scene.mp4"
    call("export_video", output_path=str(invalid_video), renderer="standard", samples=2, error=True)
    assert not invalid_video.parent.exists()

    for samples in (2, 4):
        count, reference = realistic_reference(samples)
        assert count == samples
        destination = root / f"quality-{samples}"
        started = call("export_image_sequence", output_directory=str(destination),
                       **dict(base, renderer="realistic", samples=samples, end_frame=3))
        assert started["samples_override"] == samples and started["total_frames"] == 1, started
        quality = terminal(started["job_id"])
        assert quality["state"] == "succeeded" and quality["frames_done"] == 1, quality
        assert quality["samples_override"] == samples and quality["last_frame_samples"] == samples
        assert quality["completed_samples"] == samples
        assert png(destination / "frame_1.png") == reference, (samples, "Realistic sequence and preview differ")
        restored()
        assert call("get_app_state")["project_render_samples"] == before["project_render_samples"]
    assert realistic_reference() == (default_samples, default_image)
    save_result = call("project_action", action="save")
    resaved = None
    try:
        if save_result["saved"]:
            resaved = project.read_bytes()
    except OSError as exc:
        report_save_failure(save_result, source, None, repr(exc))
        raise
    if not save_result["saved"] or resaved != source:
        read_error = None
        if not save_result["saved"]:
            try:
                resaved = project.read_bytes()
            except OSError as exc:
                read_error = repr(exc)
        report_save_failure(save_result, source, resaved, read_error)
    assert save_result["saved"] and resaved == source
    print("Realistic PNG sequence sample overrides matched exact native preview bytes and did not mutate preset or project", flush=True)

    target = root / "quality-retry.mp4"
    options = dict(output_path=str(target), camera_save_id=camera, width=96, height=64,
                   renderer="realistic", samples=2, fps=30, start_frame=0, end_frame=30, include_audio=False)
    assert not call("render_queue_status")["jobs"]
    call("render_queue_add", jobs=[dict(options, renderer="quick")], error=True)
    assert not call("render_queue_status")["jobs"] and not target.exists()
    queued = call("render_queue_add", jobs=[options])
    jid = queued["jobs"][0]["job_id"]
    assert queued["jobs"][0]["options"]["samples"] == 2
    manifest = Path(queued["manifest_path"])
    assert json.loads(manifest.read_bytes())["jobs"][0]["options"]["samples"] == 2
    call("render_queue_control", action="start")
    running = wait(lambda: (q if (q := call("render_queue_status")).get("active_job_id") == jid and q["jobs"][0]["frames_done"] >= 1 else None))
    live = call("get_export_status")
    assert live["samples_override"] == 2 and live["last_frame_samples"] == 2
    call("render_queue_control", action="cancel", job_id=jid)
    stopped = wait(lambda: (q if (q := call("render_queue_status")).get("active_job_id") is None else None))
    assert stopped["jobs"][0]["state"] == "cancelled" and not target.exists(), stopped
    interrupted = call("get_export_status")
    assert interrupted["state"] == "cancelled" and interrupted["completed_samples"] == interrupted["frames_done"] * 2
    partial = Path(stopped["jobs"][0]["temporary_path"])
    partial_bytes = partial.read_bytes() if partial.is_file() else None
    restored()
    call("render_queue_control", action="retry", job_id=jid)
    call("render_queue_control", action="resume")
    result = wait(lambda: (q if (q := call("render_queue_status"))["state"] == "finished" else None))
    assert result["jobs"][0]["state"] == "succeeded" and result["jobs"][0]["attempts"] == 2, result
    assert result["jobs"][0]["options"]["samples"] == 2 and result["jobs"][0]["frames_done"] == 30
    done = call("get_export_status")
    assert done["state"] == "succeeded" and done["completed_samples"] == 60 and done["last_frame_samples"] == 2, done
    assert target.is_file() and target.read_bytes()[4:8] == b"ftyp"
    if partial_bytes is not None:
        assert partial.read_bytes() == partial_bytes
    call("render_queue_control", action="clear")
    restored()
    assert realistic_reference() == (default_samples, default_image)
    print("Realistic queued video kept its sample override across actual cancellation and retry, with exact completed sample counts", flush=True)
