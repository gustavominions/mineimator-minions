import argparse
import json
from pathlib import Path
import tempfile
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="native project playback tempo regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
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
    assert not result.get("isError", False), (name, args, result)
    return json.loads(result["content"][0]["text"])


def check_state(state, tempo, length):
    assert state["project_tempo"] == tempo, state
    assert state["timeline_length"] == length, state
    assert not state["timeline_playing"], state


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-tempo-") as tmp:
    root = Path(tmp)
    project = root / "project"
    source = root / "silence.wav"
    with wave.open(str(source), "wb") as audio:
        audio.setnchannels(2)
        audio.setsampwidth(2)
        audio.setframerate(44100)
        audio.writeframes(bytes(2 * 44100 * 2 * 2))

    call("project_action", action="new", name="tempo", folder=str(project))
    call("set_playback", tempo=24, playing=False, marker=0)
    resource = call("import_asset", path=str(source), type="sound")
    sound = resource["save_id"]
    deadline = time.monotonic() + 30
    while not resource["ready"]:
        assert time.monotonic() < deadline, resource
        time.sleep(0.1)
        if not call("get_app_state")["assets_ready"]:
            continue
        resource = next(r for r in call("list_resources")["resources"] if r["save_id"] == sound)
    track = call("create_object", type="audio_track", name="tempo-track")["save_id"]
    call("add_keyframe", save_id=track, frame=7, values={
        "SOUND_OBJ": sound, "SOUND_PITCH": 1, "SOUND_START": 0, "SOUND_END": 0,
    })
    call("set_playback", marker=0, playing=False)
    check_state(call("get_app_state"), 24, 55)

    def check_sound():
        timeline = call("get_timeline", save_id=track)
        keyframe = next(k for k in timeline["keyframes"] if k["frame"] == 7)
        assert keyframe["values"]["SOUND_OBJ"] == sound, keyframe

    check_sound()
    path = Path(call("project_action", action="save")["path"])
    before = call("get_app_state")
    assert not before["project_changed"], before
    state = call("set_playback", tempo=24)
    check_state(state, 24, 55)
    assert not state["project_changed"], state

    state = call("set_playback", tempo=48)
    check_state(state, 48, 103)
    assert state["project_changed"], state
    assert state["selected_save_ids"] == before["selected_save_ids"], (before, state)
    check_sound()
    check_state(call("set_playback", tempo=48), 48, 103)
    call("history_action", action="undo")
    check_state(call("get_app_state"), 24, 55)
    check_sound()
    check_state(call("set_playback", tempo=24), 24, 55)
    call("history_action", action="redo")
    check_state(call("get_app_state"), 48, 103)
    check_sound()

    check_state(call("set_playback", tempo=0), 1, 9)
    call("history_action", action="undo")
    check_state(call("get_app_state"), 48, 103)
    check_sound()
    assert call("project_action", action="save")["saved"]
    check_state(call("get_app_state"), 48, 103)
    assert call("project_action", action="open", path=str(path))["loaded"]
    deadline = time.monotonic() + 30
    while not call("get_app_state")["assets_ready"]:
        assert time.monotonic() < deadline
        time.sleep(0.1)
    deadline = time.monotonic() + 30
    while not next(r for r in call("list_resources")["resources"] if r["save_id"] == sound)["ready"]:
        assert time.monotonic() < deadline
        time.sleep(0.1)
    check_state(call("get_app_state"), 48, 103)
    check_sound()

print("project tempo updates audio timeline length, dirty state, undo, redo and persistence")
