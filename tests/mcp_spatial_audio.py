import argparse
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="native spatial audio regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
rate = 44100


def call(name, /, *, error=False, **args):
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
    assert result.get("isError", False) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def tone(path, count, frequency):
    samples = [(round(12000 * math.sin(2 * math.pi * frequency * i / rate)),
                round(-8000 * math.sin(2 * math.pi * frequency * i / rate))) for i in range(count)]
    with wave.open(str(path), "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(b"".join(struct.pack("<hh", *pair) for pair in samples))
    return samples


def ready(filename):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        app = call("get_app_state")
        matches = [r for r in call("list_resources")["resources"] if r["filename"] == filename]
        if app["assets_ready"] and not app["window_state"] and len(matches) == 1 and matches[0]["ready"]:
            return matches[0]["save_id"]
        time.sleep(0.15)
    raise AssertionError(("sound resource did not become ready", filename))



assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-spatial-audio-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="spatial audio", folder=str(root / "project"))
    tone(root / "tone.wav", 4410, 700)
    imported = call("import_asset", path=str(root / "tone.wav"), type="sound")
    source = ready(imported["filename"])
    camera = call("create_object", type="camera", name="listener")["save_id"]
    call("set_timeline_values", save_id=camera, frame=0, values={
        "POS_X": 0, "POS_Y": 0, "POS_Z": 0, "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 0})
    track_a = call("create_object", type="audio_track", name="right")["save_id"]
    track_b = call("create_object", type="audio_track", name="left")["save_id"]
    locked = call("create_object", type="audio_track", name="locked")["save_id"]
    call("set_timeline_flags", save_id=locked, lock=True)
    def settings():
        return [call("get_audio_spatial", save_id=track) for track in (track_a, track_b)]
    def set_property(property, a, b, error=False):
        return call("set_audio_spatial", property=property, error=error, targets=[
            {"save_id": track_a, "value": a}, {"save_id": track_b, "value": b}])
    call("select_timelines", save_ids=[camera])
    call("set_playback", marker=0)
    call("project_action", action="save")
    initial = settings()
    assert all(not row["enabled"] and row["gain"] == 1 and row["pan"] == 0 for row in initial), initial
    for targets in (
        [{"save_id": track_a, "value": True}, {"save_id": locked, "value": True}],
        [{"save_id": track_a, "value": True}, {"save_id": track_a, "value": True}],
        [{"save_id": track_a, "value": True}, {"save_id": camera, "value": True}],
        [{"save_id": track_a, "value": True}, {"save_id": track_b, "value": 1}],
    ):
        call("set_audio_spatial", property="enabled", targets=targets, error=True)
    assert settings() == initial and not call("get_app_state")["project_changed"]
    result = set_property("enabled", True, True)
    assert result["changed"] == 2 and result["undo_grouped"], result
    assert all(row["enabled"] for row in settings())
    call("history_action", action="undo")
    assert settings() == initial
    call("history_action", action="redo")
    assert all(row["enabled"] for row in settings())
    for track, x in ((track_a, 50), (track_b, -100)):
        call("add_keyframe", save_id=track, frame=0, values={
            "sound_obj": source, "sound_volume": 0.5, "POS_X": x, "POS_Y": 0, "POS_Z": 0})
    call("select_timelines", save_ids=[camera])
    call("set_playback", marker=0)
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        before_radius = settings()
        if all(row["camera_save_id"] == camera for row in before_radius):
            break
        time.sleep(0.1)
    assert all(row["camera_save_id"] == camera for row in before_radius), before_radius
    assert call("get_timeline", save_id=track_a)["world_pos"] == [50, 0, 0]
    assert call("get_timeline", save_id=track_b)["world_pos"] == [-100, 0, 0]
    assert [row["distance"] for row in before_radius] == [50, 100], before_radius
    assert [row["pan"] for row in before_radius] == [1, -1], before_radius
    def meter():
        return [call("get_audio_track_meter", save_id=track, frame=0, samples=1024) for track in (track_a, track_b)]
    before_meter = meter()
    assert all(row["active_clips"] == 1 and max(row["peak"]) > 0 for row in before_meter)
    call("project_action", action="save")
    state = call("get_app_state")
    for property, a, b in (("radius", 100, -1), ("falloff", 2, 17), ("radius", 100, True), ("unknown", 1, 1)):
        set_property(property, a, b, error=True)
        assert settings() == before_radius and meter() == before_meter
        assert not call("get_app_state")["project_changed"]
    radius = set_property("radius", 100, 200)
    assert radius["changed"] == 2 and radius["undo_grouped"]
    after_radius = settings()
    assert [row["radius"] for row in after_radius] == [100, 200]
    for row in after_radius:
        assert row["gain"] == math.pow(0.5, row["falloff"]), row
    falloff = set_property("falloff", 2, 4)
    assert falloff["changed"] == 2 and falloff["undo_grouped"]
    final = settings()
    assert [row["gain"] for row in final] == [0.25, 0.0625], final
    assert [row["pan"] for row in final] == [1, -1], final
    assert [row["falloff"] for row in final] == [2, 4]
    assert meter() == before_meter
    assert set_property("falloff", 2, 4)["changed"] == 0
    for field in ("timeline_marker", "selected_save_ids"):
        assert call("get_app_state")[field] == state[field]
    call("history_action", action="undo")
    assert settings() == after_radius and meter() == before_meter
    call("history_action", action="undo")
    assert settings() == before_radius and meter() == before_meter
    call("history_action", action="redo")
    assert settings() == after_radius
    call("history_action", action="redo")
    assert settings() == final and meter() == before_meter
    saved = call("project_action", action="save")["path"]
    assert call("project_action", action="open", path=saved)["loaded"]
    ready(imported["filename"])
    call("select_timelines", save_ids=[camera])
    call("set_playback", marker=0)
    assert settings() == final and meter() == before_meter
    print("native spatial audio grouped controls, exact camera attenuation and pan, unchanged source meters, history and persistence")
