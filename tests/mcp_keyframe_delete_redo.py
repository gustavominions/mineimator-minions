import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native keyframe deletion history regression for a disposable editor")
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
with tempfile.TemporaryDirectory(prefix="minions-keyframe-redo-") as tmp:
    call("project_action", action="new", name="keyframe-redo", folder=tmp)
    a = call("create_object", type="cube", name="delete-target")["save_id"]
    b = call("create_object", type="cube", name="other-target")["save_id"]
    for sid, offset in ((a, 10), (b, 100)):
        call("set_keyframes", save_id=sid, keyframes=[
            {"frame": frame, "values": {"POS_X": offset + frame, "POS_Z": offset - frame}}
            for frame in (0, 4, 8, 12)
        ])
    call("set_playback", marker=4, playing=False)
    originals = {a: keys(a), b: keys(b)}
    assert set(originals[a]) == set(originals[b]) == {0, 4, 8, 12}, originals
    remaining = {f: values for f, values in originals[a].items() if f != 4}

    deleted = call("delete_keyframe", save_id=a, frame=4)
    assert deleted["removed"] == 1 and deleted["frame"] == 4, deleted
    assert_keys(a, remaining)
    assert_keys(b, originals[b])
    call("history_action", action="undo")
    assert_keys(a, originals[a])
    assert_keys(b, originals[b])
    call("select_timelines", save_ids=[b])
    assert call("get_app_state")["selected_save_ids"] == [b]
    call("history_action", action="redo")
    assert_keys(a, remaining)
    assert_keys(b, originals[b])
    call("history_action", action="undo")
    assert_keys(a, originals[a])
    assert_keys(b, originals[b])
    call("select_timelines", save_ids=[])
    call("history_action", action="redo")
    assert_keys(a, remaining)
    assert_keys(b, originals[b])
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    assert_keys(a, remaining)
    assert_keys(b, originals[b])

print("native keyframe deletion redo restores recorded selection")
