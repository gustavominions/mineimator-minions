import argparse
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="sample-accurate audio export regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
ffmpeg = shutil.which("ffmpeg")
ffprobe = shutil.which("ffprobe")
assert ffmpeg and ffprobe
rate = 44100
source_samples = 2205
pitch = 1.5
volume = 0.5
trim = 0.004
extension = 0.2
tone = [round(18000 * math.sin(2 * math.pi * 1000 * i / rate)) for i in range(source_samples)]


def call(name, /, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        response = json.load(response)
    assert "error" not in response, response
    result = response["result"]
    assert not result.get("isError", False), (name, args, result)
    return json.loads(result["content"][0]["text"])


def count_samples(seconds):
    return math.floor(seconds * rate + 0.5)


def wait_resource(filename):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        app = call("get_app_state")
        matches = [r for r in call("list_resources")["resources"] if r["filename"] == filename]
        if app["assets_ready"] and not app["window_state"] and len(matches) == 1 and matches[0]["ready"]:
            return matches[0]["save_id"]
        time.sleep(0.15)
    raise AssertionError("sound resource was not ready")


def keyframe(audio, frame):
    matches = [k for k in call("get_timeline", save_id=audio)["keyframes"] if k["frame"] == frame]
    assert len(matches) == 1, matches
    return {k.lower(): v for k, v in matches[0]["values"].items()}


def check_controls(audio, sound, frame, gain):
    values = keyframe(audio, frame)
    assert values["sound_obj"] == sound, values
    for key, expected in (("sound_volume", gain), ("sound_pitch", pitch), ("sound_start", trim), ("sound_end", extension)):
        assert math.isclose(values[key], expected, rel_tol=0, abs_tol=1e-7), (key, values, expected)


def export(path, camera, start, end, tempo):
    request = call("export_video", output_path=str(path), width=96, height=64,
                   fps=30, renderer="quick", include_audio=True,
                   start_frame=start, end_frame=end, camera_save_id=camera)
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        status = call("get_export_status", job_id=request["job_id"])
        if status["state"] not in ("starting", "running"):
            break
        time.sleep(0.15)
    else:
        raise AssertionError("audio video export timed out")
    assert status["state"] == "succeeded" and status["frames_done"] == status["total_frames"], status
    assert path.is_file() and path.stat().st_size > 0
    streams = json.loads(subprocess.check_output([
        ffprobe, "-v", "error", "-show_entries",
        "stream=codec_type,start_time,duration,sample_rate", "-of", "json", str(path)
    ]))["streams"]
    video, audio = [next(s for s in streams if s["codec_type"] == kind) for kind in ("video", "audio")]
    expected_duration = request["total_frames"] / request["fps"]
    assert audio["sample_rate"] == str(rate), audio
    assert abs(float(video["start_time"])) <= 1 / 30
    assert abs(float(audio["start_time"])) <= 1 / rate, audio
    assert abs(float(video["duration"]) - expected_duration) <= 1 / 30 + 1e-6, (video, request)
    assert abs(float(audio["duration"]) - expected_duration) <= 1152 / rate + 1e-6, (audio, request)
    raw = subprocess.check_output([
        ffmpeg, "-v", "error", "-i", str(path), "-map", "0:a:0", "-f", "f32le", "-ac", "2", "-ar", str(rate), "-"
    ])
    assert len(raw) % 8 == 0
    left = [v[0] for v in struct.iter_unpack("<ff", raw)]
    assert len(left) >= count_samples(expected_duration) - 1152
    return left


def rms(values):
    return math.sqrt(sum(v * v for v in values) / len(values))


def verify_signal(pcm, clip_frame, export_start, tempo):
    first = count_samples(max(0, clip_frame - export_start) / tempo)
    progress = count_samples(trim + max(0, export_start - clip_frame) / tempo)
    last = first + math.ceil(source_samples / pitch + count_samples(extension) - progress)
    assert last < len(pcm) - 256, (first, last, len(pcm))
    if first > 256:
        assert rms(pcm[:first - 128]) < 0.015
    assert rms(pcm[last + 128:]) < 0.015
    active = pcm[first + 128:last - 128]
    windows = [rms(active[i:i+128]) for i in range(0, len(active) - 127, 128)]
    assert windows and min(windows) > 0.08, (first, last, min(windows), windows)
    # Lossy AAC is not a PCM identity oracle; compare the sustained reference tone phase and energy.
    reference = [tone[int((progress + i - first) * pitch) % source_samples] * volume / 32768.0
                 for i in range(first + 128, last - 128)]
    correlation = max(
        sum(a * b for a, b in zip(active[3:-3], reference[3+shift:len(reference)-3+shift])) /
        (math.sqrt(sum(a*a for a in active[3:-3])) *
         math.sqrt(sum(b*b for b in reference[3+shift:len(reference)-3+shift])))
        for shift in range(-3, 4)
    )
    assert correlation > 0.95, (first, last, correlation)
    # Verify onset/end energy is present near the sample boundary, not shifted by an AAC packet.
    if first > 0:
        assert rms(pcm[first + 32:first + 128]) > 0.065
    assert rms(pcm[last - 128:last - 32]) > 0.065
    print(f"audio range {first}:{last} min_window_rms={min(windows):.5f} correlation={correlation:.5f}", flush=True)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-audio-sync-") as tmp:
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="audio-sync", folder=str(project))
    source = root / "test-tone.wav"
    with wave.open(str(source), "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(b"".join(struct.pack("<hh", s, s) for s in tone))
    resource = call("import_asset", path=str(source), type="sound")
    sound = wait_resource(resource["filename"])
    camera = call("create_object", type="camera", name="audio-sync-camera")["save_id"]
    audio = call("create_object", type="audio_track", name="audio-sync-track")["save_id"]
    tempo = call("get_app_state")["project_tempo"]
    clip_frame = 1
    values = {"sound_obj": sound, "sound_volume": volume, "sound_pitch": pitch,
              "sound_start": trim, "sound_end": extension}
    call("add_keyframe", save_id=audio, frame=clip_frame, values=values)
    check_controls(audio, sound, clip_frame, volume)
    call("set_timeline_values", save_id=audio, frame=clip_frame, values={"sound_volume": 0.25})
    check_controls(audio, sound, clip_frame, 0.25)
    call("history_action", action="undo")
    check_controls(audio, sound, clip_frame, volume)
    call("history_action", action="redo")
    check_controls(audio, sound, clip_frame, 0.25)
    call("history_action", action="undo")
    check_controls(audio, sound, clip_frame, volume)
    saved = call("project_action", action="save")["path"]
    assert call("project_action", action="open", path=saved)["loaded"]
    sound = wait_resource(resource["filename"])
    audio = call("get_timeline", name="audio-sync-track")["save_id"]
    camera = call("get_timeline", name="audio-sync-camera")["save_id"]
    check_controls(audio, sound, clip_frame, volume)
    end = math.ceil(tempo * 0.5)
    verify_signal(export(root / "full.mp4", camera, 0, end, tempo), clip_frame, 0, tempo)
    partial = clip_frame + 1
    verify_signal(export(root / "partial.mp4", camera, partial, end + partial, tempo), clip_frame, partial, tempo)
    print("native audio clip trims, pitch, looping, undo/redo, reopen and video audio timebase verified")
    fade = 0.15
    envelope = call("configure_audio_envelope", save_id=audio, fade_in_seconds=fade,
                    fade_out_seconds=0.0, pan=0.0, fade_curve="linear")
    assert math.isclose(envelope["fade_in_seconds"], fade, abs_tol=1e-7), envelope
    assert envelope["fade_curve"] == "linear", envelope
    partial = clip_frame + max(1, round(tempo * 0.08))
    elapsed = (partial - clip_frame) / tempo
    assert 0.025 <= elapsed < fade, elapsed
    full = export(root / "fade-full.mp4", camera, 0, end, tempo)
    sliced = export(root / "fade-partial.mp4", camera, partial, end + partial, tempo)
    # compare actual decoded AAC energy at the same project timestamp
    start = count_samples(partial / tempo) + 256
    onset = count_samples(clip_frame / tempo) + 256
    full_rms = rms(full[start:start + 512])
    partial_rms = rms(sliced[256:768])
    onset_rms = rms(full[onset:onset + 512])
    assert full_rms > 0.04 and onset_rms < full_rms * 0.35, (full_rms, onset_rms, elapsed)
    ratio = partial_rms / full_rms
    print(f"native partial audio fade ratio={ratio:.5f} full={full_rms:.5f} partial={partial_rms:.5f} onset={onset_rms:.5f}", flush=True)
    assert 0.0 < ratio < 0.35, ("expected partial-export fade restart", ratio, elapsed)
    print("native partial audio export restarts authored fade despite matching project timestamp", flush=True)

