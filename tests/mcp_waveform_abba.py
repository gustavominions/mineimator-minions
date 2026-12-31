import argparse
import hashlib
import json
from pathlib import Path
import shutil
import statistics
import struct
import subprocess
import tempfile
import time
import urllib.request
import wave

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--editor-log", required=True, type=Path)
args = parser.parse_args()
url = f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid = 0

def call(name, /, **params):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": params}}).encode()
    request = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(request, timeout=90) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, params, result)
    return json.loads(result["content"][0]["text"])

def wait(fn, timeout=120):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(.1)
    raise AssertionError("native audio fixture timed out")

def ready(filename):
    state = call("get_app_state")
    if not state["assets_ready"] or state["window_state"]:
        return None
    return next((row for row in call("list_resources")["resources"]
                 if row["filename"] == filename and row["ready"]), None)

def source(path, rate, frames):
    bucket = 441
    block = []
    for j in range(bucket * 7):
        i = j % bucket
        group = j // bucket
        a = (i * 97 + group * 101) % 30001
        b = (i * 79 + group * 59) % 30001
        if group == 0:
            a, b = -32768 if i == 19 else -a, -b
        elif group == 1:
            a, b = a, 32767 if i == 101 else b
        elif group == 2:
            a = b = 0
        elif group == 3:
            a, b = a, -b
        elif group == 4:
            a, b = -a, b
        else:
            a, b = (i % 201) - 100, (i % 37) - 18
        block.append((a, b))
    packed = b"".join(struct.pack("<hh", *pair) for pair in block)
    cycles, tail = divmod(frames, len(block))
    raw = packed * cycles + packed[:tail * 4]
    with wave.open(str(path), "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(rate)
        out.writeframes(raw)
    def peak(part):
        both = [0] + [v for pair in part for v in pair]
        return [min(both) / 32767, max(both) / 32767]
    expected = [peak(block[i:i+bucket]) for i in range(0, len(block), bucket)] * cycles
    expected += [peak(block[i:min(i+bucket, tail)]) for i in range(0, tail, bucket)]
    return hashlib.sha256(raw).hexdigest(), expected

def waveform(sid, filename):
    pages = []
    offset = 0
    while offset is not None:
        page = call("get_audio_waveform", resource_save_id=sid, offset=offset, limit=1024)
        assert page.pop("filename") == filename and page.pop("resource_save_id") == sid
        assert page["offset"] == offset and page["bucket_samples"] == 441 and page["sample_rate"] == 44100
        assert len(page["peaks"]) == min(1024, page["bucket_count"] - offset), page
        pages.append(page)
        offset = page["next_offset"]
    count = pages[0]["bucket_count"]
    assert count == (pages[0]["samples"] + 440) // 441
    assert call("get_audio_waveform", resource_save_id=sid, offset=count, limit=1)["peaks"] == []
    return pages

def export(path, sid):
    call("set_playback", tempo=30, marker=0, playing=False)
    camera = call("create_object", type="camera", name="waveform-camera")["save_id"]
    track = call("create_object", type="audio_track", name="waveform-track")["save_id"]
    call("add_keyframe", save_id=track, frame=0, values={"sound_obj": sid, "sound_volume": 0.1})
    job = call("export_video", output_path=str(path), width=96, height=64, renderer="quick",
               fps=30, include_audio=True, watermark=False, start_frame=0, end_frame=12,
               camera_save_id=camera)
    assert job["total_frames"] == 12, job
    def finished():
        status = call("get_export_status", job_id=job["job_id"])
        return status if status["state"] not in ("starting", "running") else None
    status = wait(finished)
    assert status["state"] == "succeeded" and status["frames_done"] == 12, status
    info = json.loads(subprocess.check_output(["ffprobe","-v","error","-count_frames","-show_entries",
            "stream=codec_type,codec_name,width,height,r_frame_rate,nb_read_frames,start_time,duration,sample_rate",
            "-of","json",str(path)]))["streams"]
    v, a = [next(s for s in info if s["codec_type"] == kind) for kind in ("video","audio")]
    assert v["codec_name"] == "h264" and a["codec_name"] == "aac", info
    assert int(v["nb_read_frames"]) == 12 and a["sample_rate"] == "44100", info
    assert abs(float(v["duration"]) - 0.4) <= 1/30 and abs(float(a["duration"]) - 0.4) <= 1152/44100, info
    video = subprocess.check_output(["ffmpeg","-v","error","-i",str(path),"-map","0:v:0",
                                      "-pix_fmt","rgba","-f","rawvideo","-"])
    audio = subprocess.check_output(["ffmpeg","-v","error","-i",str(path),"-map","0:a:0",
                                      "-f","f32le","-ac","2","-ar","44100","-"])
    assert len(video) == 12 * 96 * 64 * 4 and len(audio) >= (17640-1152)*8
    assert any(abs(v[0]) > .01 for v in struct.iter_unpack("<f", audio))
    return info, hashlib.sha256(video).hexdigest(), hashlib.sha256(audio).hexdigest()

def trace(name):
    prefix = f"WAVEFORM_ABBA {name} "
    def read():
        lines = [line for line in args.editor_log.read_text(errors="replace").splitlines() if line.startswith(prefix)]
        if not lines:
            return None
        assert len(lines) == 1, lines
        fields = lines[0].split()
        assert len(fields) == 7 and fields[2] == "1", fields
        return int(fields[3]), int(fields[4]), int(fields[5]), fields[6]
    return wait(read)

with tempfile.TemporaryDirectory(prefix="waveform-abba-") as tmp:
    root = Path(tmp)
    for case, rate, frames in (("short", 44100, 44103), ("pcm", 44100, 44100*120+17),
                               ("resample", 48000, 48000*120+13)):
        original = root / f"{case}.wav"
        raw_hash, expected = source(original, rate, frames)
        reference, native_hash, export_ref = None, None, None
        timings = {"a": [], "b": []}
        done = set()
        for n, variant in enumerate("abbaabba"):
            name = f"wave-abba-{variant}-{case}-{n}"
            path = root / (name + ".wav")
            shutil.copyfile(original, path)
            call("project_action", action="new", name=name, folder=str(root/name))
            imported = call("import_asset", type="sound", path=str(path))
            resource = wait(lambda: ready(imported["filename"]))
            sid = resource["save_id"]
            pages = waveform(sid, imported["filename"])
            samples, peak_ns, elapsed_ns, pcm_hash = trace(name)
            assert samples == pages[0]["samples"]
            if rate == 44100:
                actual = [peak for page in pages for peak in page["peaks"]]
                assert samples == frames and raw_hash == pcm_hash
                assert len(actual) == len(expected)
                assert all(abs(a-b) < 1e-10 for pair, exp in zip(actual, expected) for a,b in zip(pair, exp))
            if reference is None:
                reference, native_hash = pages, pcm_hash
            else:
                assert pages == reference and pcm_hash == native_hash
            if variant not in done:
                result = export(root/(name+".mp4"), sid)
                if export_ref is None:
                    export_ref = result
                else:
                    assert result == export_ref, (result, export_ref)
                done.add(variant)
            timings[variant].append({"peak_ms": peak_ns/1e6, "decode_ms": elapsed_ns/1e6})
            print("native waveform trial", case, variant, timings[variant][-1], pcm_hash, flush=True)
        median = {v: {k: statistics.median(t[k] for t in trials) for k in trials[0]} for v,trials in timings.items()}
        print("native waveform ABBA", json.dumps({"case": case, "timings": timings, "median": median,
              "pcm": native_hash, "export": export_ref}, sort_keys=True), flush=True)
    call("project_action", action="new", name="waveform-finished", folder=tmp)
print("native waveform ABBA exact PCM, all paginated peaks, AAC/video export and timebase", flush=True)
