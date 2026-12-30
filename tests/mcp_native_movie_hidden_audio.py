import argparse
import json
import math
from pathlib import Path
import struct
import subprocess
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="native GUI movie hidden audio fixture and output oracle")
parser.add_argument("--disposable-editor", type=int)
parser.add_argument("--fixture-directory", required=True, type=Path)
parser.add_argument("--verify", action="store_true")
opts = parser.parse_args()
root = opts.fixture_directory.resolve()
rate = 44100

if opts.verify:
    assert opts.disposable_editor is None
    for name, gain in (("excluded.mp4", 0.2), ("included.mp4", 0.8)):
        path = root / name
        raw = subprocess.check_output(["ffmpeg", "-v", "error", "-i", str(path), "-map", "0:a:0",
                                       "-ac", "2", "-ar", str(rate), "-f", "s16le", "-"])
        assert len(raw) >= 4 * rate * 0.8, (name, len(raw))
        pcm = list(struct.iter_unpack("<hh", raw))
        middle = pcm[8820:35280]
        expected = 10000 * gain / math.sqrt(2)
        for channel in (0, 1):
            rms = math.sqrt(sum(v[channel] ** 2 for v in middle) / len(middle))
            assert math.isclose(rms, expected, rel_tol=0.12), (name, channel, rms, expected)
        info = json.loads(subprocess.check_output(["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(path)]))
        video = next(s for s in info["streams"] if s["codec_type"] == "video")
        assert video["width"] == video["height"] == 64 and int(video["nb_frames"]) == 20, video
        print(name, "native AAC tone RMS", round(rms, 3), flush=True)
    print("native GUI MP4 visibility schedules exact expected visible/hidden clip gains", flush=True)
    raise SystemExit(0)

assert opts.disposable_editor is not None
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        body = json.load(response)
    assert "error" not in body, body
    result = body["result"]
    assert not result.get("isError"), result
    return json.loads(result["content"][0]["text"])


root.mkdir(parents=True, exist_ok=False)
path = root / "test-tone.wav"
with wave.open(str(path), "wb") as output:
    output.setnchannels(2)
    output.setsampwidth(2)
    output.setframerate(rate)
    pcm = [round(10000 * math.sin(2 * math.pi * 997 * i / rate)) for i in range(rate)]
    output.writeframes(b"".join(struct.pack("<hh", v, v) for v in pcm))
call("project_action", action="new", name="audio-hidden", folder=str(root / "project"))
call("set_playback", tempo=20)
source = call("import_asset", path=str(path), type="sound")
deadline = time.monotonic() + 90
while time.monotonic() < deadline:
    state = call("get_app_state")
    matches = [r for r in call("list_resources")["resources"] if r["filename"] == source["filename"]]
    if state["assets_ready"] and not state["window_state"] and len(matches) == 1 and matches[0]["ready"]:
        break
    time.sleep(0.15)
else:
    raise AssertionError("sound not ready")
sid = matches[0]["save_id"]
camera = call("create_object", type="camera")["save_id"]
call("add_keyframe", save_id=camera, frame=20)
for name, gain, muted in (("visible-tone", 0.2, False), ("hidden-tone", 0.6, True)):
    track = call("create_object", type="audio_track", name=name)["save_id"]
    call("add_keyframe", save_id=track, frame=0, values={"sound_obj": sid, "sound_volume": gain})
    if muted:
        call("set_timeline_flags", save_id=track, hide=True)
    info = call("configure_audio_clip", save_id=track, frame=0)
    assert info["duration_frames"] == 20 and info["volume"] == gain, info
saved = call("project_action", action="save")["path"]
assert Path(saved).resolve() == (root / "project" / "audio-hidden.miproject").resolve()
print("native GUI hidden audio export fixture generated", flush=True)
