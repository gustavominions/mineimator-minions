import argparse
import json
import math
from pathlib import Path
import struct
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="native audio preview fixture")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--fixture-directory", type=Path, required=True)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        response = json.load(response)
    assert "error" not in response, response
    result = response["result"]
    assert not result.get("isError", False), (name, args, result)
    return json.loads(result["content"][0]["text"])


root = opts.fixture_directory
root.mkdir(parents=True, exist_ok=False)
source = root / "preview-tone.wav"
with wave.open(str(source), "wb") as output:
    output.setnchannels(2)
    output.setsampwidth(2)
    output.setframerate(44100)
    pcm = []
    for i in range(35280):
        amplitude = (3000, 12000, 20000, 6000)[i // 8820]
        sample = round(amplitude * math.sin(2 * math.pi * 1000 * i / 44100))
        pcm.append(struct.pack("<hh", sample, sample))
    output.writeframes(b"".join(pcm))
call("project_action", action="new", name="audio-preview", folder=str(root / "project"))
sound = call("import_asset", path=str(source), type="sound")
deadline = time.monotonic() + 90
while time.monotonic() < deadline:
    state = call("get_app_state")
    resources = [r for r in call("list_resources")["resources"] if r["filename"] == sound["filename"]]
    if state["assets_ready"] and not state["window_state"] and len(resources) == 1 and resources[0]["ready"]:
        sound_id = resources[0]["save_id"]
        break
    time.sleep(0.15)
else:
    raise AssertionError("sound not ready")
track = call("create_object", type="audio_track", name="preview-phase-track")["save_id"]
for frame, pitch, start, end, volume in ((5, 2.0, 0.55, 1.0, 0.6), (6, 1.0, 0.1, 0.0, 0.3)):
    call("add_keyframe", save_id=track, frame=frame, values={
        "sound_obj": sound_id, "sound_pitch": pitch, "sound_start": start, "sound_end": end, "sound_volume": volume,
    })
saved = Path(call("project_action", action="save")["path"])
assert saved.resolve() == (root / "project" / "audio-preview.miproject").resolve()
assert saved.is_file()
print("native audio preview phase fixture generated", flush=True)
