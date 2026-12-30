import argparse
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="native bounded stereo track meter regression")
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
rate = 44100
tempo = 20
source_count = 35280
clips = ((3, 0.55, 0.8, 0.8), (5, 0.65, 0.8, 0.9))
pitch = 2


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)["result"]
    assert result.get("isError", False) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def ready(filename):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        state = call("get_app_state")
        matches = [r for r in call("list_resources")["resources"] if r["filename"] == filename]
        if state["assets_ready"] and not state["window_state"] and len(matches) == 1 and matches[0]["ready"]:
            return matches[0]["save_id"]
        time.sleep(0.15)
    raise AssertionError("sound not ready")


def f32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def reference(pcm, frame, count, hidden=False):
    begin = math.floor(frame / tempo * rate + 0.5)
    peak = [0., 0.]
    power = [0., 0.]
    events = 0
    active = set()
    for sample in range(begin, begin + count):
        mixed = [0., 0.]
        for i, (start, trim, tail, gain) in enumerate(clips):
            progress = sample - start * (rate // tempo) + round(trim * rate)
            if hidden or sample < start * (rate // tempo) or (progress - round(tail * rate)) * pitch >= source_count:
                continue
            active.add(i)
            index = progress * pitch % source_count
            for c in (0, 1):
                next_value = f32(mixed[c] + f32(f32(pcm[index][c] / 32767) * f32(gain)))
                events += next_value < -1 or next_value > 1
                mixed[c] = max(-1., min(1., next_value))
        for c in (0, 1):
            peak[c] = max(peak[c], abs(mixed[c]))
            power[c] += mixed[c] ** 2
    return begin, peak, [math.sqrt(x / count) for x in power], events, len(active)


def verify(track, pcm, frame, count, hidden=False, default_frame=False):
    args = {} if default_frame else {"frame": frame}
    actual = call("get_audio_track_meter", save_id=track, samples=count, **args)
    begin, peak, rms, events, active = reference(pcm, frame, count, hidden)
    assert actual["save_id"] == track and actual["frame"] == frame and actual["samples"] == count, actual
    assert actual["first_sample"] == begin and actual["sample_rate"] == rate, actual
    assert actual["active_clips"] == active and actual["unresolved_clips"] == 0, actual
    assert actual["stage"] == "pre_spatial" and actual["hidden"] == hidden, actual
    assert actual["clipping_events"] == events, (frame, actual, events)
    for metric, expected in (("peak", peak), ("rms", rms)):
        assert all(math.isclose(a, b, rel_tol=0, abs_tol=2e-6) for a, b in zip(actual[metric], expected)), (frame, metric, actual, expected)
    return actual


with tempfile.TemporaryDirectory(prefix="minions-audio-meter-") as tmp:
    root = Path(tmp)
    path = root / "meter-tone.wav"
    pcm = [(round(30000 * math.sin(2 * math.pi * 1000 * i / rate)),
            round(-18000 * math.sin(2 * math.pi * 1000 * i / rate))) for i in range(source_count)]
    with wave.open(str(path), "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(b"".join(struct.pack("<hh", *pair) for pair in pcm))
    call("project_action", action="new", name="audio-meter", folder=str(root / "project"))
    call("set_playback", tempo=tempo)
    resource = call("import_asset", path=str(path), type="sound")
    source = ready(resource["filename"])
    track = call("create_object", type="audio_track", name="meter-track")["save_id"]
    other = call("create_object", type="camera")["save_id"]
    call("add_keyframe", save_id=other, frame=30)
    for frame, trim, tail, gain in clips:
        call("add_keyframe", save_id=track, frame=frame, values={
            "sound_obj": source, "sound_pitch": pitch, "sound_volume": gain,
            "sound_start": trim, "sound_end": tail,
        })
    call("select_timelines", save_ids=[other])
    call("set_playback", marker=5)
    saved = call("project_action", action="save")["path"]
    state = call("get_app_state")
    for frame, count in ((0, 1024), (2.99, 127), (3, 1024), (5, 4096), (15.9, 1024), (16, 1024), (20, 1), (5, 4096)):
        verify(track, pcm, frame, count)
    result = verify(track, pcm, 5, 4096, default_frame=True)
    assert result["clipping_events"] > 0 and result["peak"][0] == 1 and result["peak"][1] < 1, result
    for args in ({"samples": 0}, {"samples": 4097}, {"frame": -1}, {"frame": 2, "samples": 1.5}):
        call("get_audio_track_meter", save_id=track, error=True, **args)
    call("get_audio_track_meter", save_id=other, error=True)
    after = call("get_app_state")
    for field in ("project_changed", "timeline_marker", "selected_save_ids"):
        assert state[field] == after[field], (field, state, after)
    call("set_timeline_flags", save_id=track, hide=True)
    verify(track, pcm, 5, 4096, hidden=True)
    call("history_action", action="undo")
    verify(track, pcm, 5, 4096)
    assert call("project_action", action="open", path=saved)["loaded"]
    ready(resource["filename"])
    track = call("get_timeline", name="meter-track")["save_id"]
    verify(track, pcm, 5, 4096)
    print("native stereo track meter overlap, pitch, loops, clipping, mute, history and read-only state verified")
