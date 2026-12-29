import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native batched keyframe deletion regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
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
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def keys(sid):
    timeline = call("get_timeline", save_id=sid)
    return {key["frame"]: key["values"] for key in timeline["keyframes"]}


def assert_keys(sid, expected):
    actual = keys(sid)
    assert actual == expected, (sid, expected, actual)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-keyframe-delete-batch-") as tmp:
    call("project_action", action="new", name="keyframe-delete-batch", folder=tmp)
    a = call("create_object", type="cube", name="batch-target")["save_id"]
    b = call("create_object", type="cube", name="other-target")["save_id"]
    for sid, offset, frames in ((a, 10, (0, 4, 8, 12, 16)), (b, 100, (0, 4, 8, 12))):
        call("set_keyframes", save_id=sid, keyframes=[
            {"frame": frame, "values": {"POS_X": offset + frame, "POS_Z": offset - frame}}
            for frame in frames
        ])
    call("set_playback", marker=4, playing=False)
    call("select_timelines", save_ids=[b])
    saved = call("project_action", action="save")
    assert saved["saved"]
    originals = {a: keys(a), b: keys(b)}
    assert set(originals[a]) == {0, 4, 8, 12, 16}
    assert set(originals[b]) == {0, 4, 8, 12}

    def assert_scene(expected_a, length):
        assert_keys(a, expected_a)
        assert_keys(b, originals[b])
        state = call("get_app_state")
        assert state["timeline_length"] == length, state

    def unchanged():
        assert_scene(originals[a], 16)
        state = call("get_app_state")
        assert state["selected_save_ids"] == [b] and not state["project_changed"], state
        assert state["timeline_marker"] == 4 and not state["timeline_playing"], state

    unchanged()
    for invalid in ([4, 99], [4, 4], [4, 8.5], "4"):
        call("delete_keyframes", save_id=a, frames=invalid, error=True)
        unchanged()
    empty = call("delete_keyframes", save_id=a, frames=[])
    assert empty == {"save_id": a, "undo_grouped": True, "removed": 0, "frames": []}, empty
    unchanged()

    selected = [16, 0, 8]
    remaining = {frame: values for frame, values in originals[a].items() if frame not in selected}
    result = call("delete_keyframes", save_id=a, frames=selected)
    assert result == {"save_id": a, "undo_grouped": True, "removed": 3, "frames": selected}, result
    assert_scene(remaining, 12)
    assert call("get_app_state")["project_changed"]

    call("history_action", action="undo")
    assert_scene(originals[a], 16)
    call("select_timelines", save_ids=[b])
    call("delete_keyframes", save_id=a, frames=[])
    call("history_action", action="redo")
    assert_scene(remaining, 12)
    call("history_action", action="undo")
    assert_scene(originals[a], 16)
    call("select_timelines", save_ids=[])
    call("history_action", action="redo")
    assert_scene(remaining, 12)

    saved = call("project_action", action="save")
    assert saved["saved"]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    assert_scene(remaining, 12)
    assert not call("get_app_state")["project_changed"]

    final_frames = list(remaining)
    result = call("delete_keyframes", save_id=a, frames=final_frames)
    assert result["removed"] == len(final_frames)
    assert_scene({}, 12)
    call("history_action", action="undo")
    assert_scene(remaining, 12)

print("batch keyframe deletion validates first, supports frame zero, one undo, target redo and persistence")
