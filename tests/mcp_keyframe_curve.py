import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="keyframe curve regression test for a disposable editor")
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
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result


def curves(timeline):
    data = call("get_timeline", save_id=timeline)
    return {item["frame"]: item["curve"] for item in data["keyframes"]}


def position(timeline, marker):
    call("set_playback", marker=marker, playing=False)
    return call("get_timeline", save_id=timeline)["values"].get("POS_X", 0)


assert call("get_app_state")["assets_ready"]
transitions = call("list_enums")["transitions"]
assert len(transitions) == len(set(transitions))
assert {"linear", "instant", "bezier", "easeinquad"}.issubset(transitions)
with tempfile.TemporaryDirectory(prefix="minions-curves-") as tmp:
    call("project_action", action="new", name="curve-test", folder=tmp)
    timeline = call("create_object", type="cube", name="curve-target")["save_id"]
    call("add_keyframe", save_id=timeline, frame=0, values={"POS_X": 0})
    call("add_keyframe", save_id=timeline, frame=10, values={"POS_X": 80})
    default = {"transition": "linear", "ease_in": [1, 0], "ease_out": [0, 1]}
    assert curves(timeline) == {0: default, 10: default}
    assert abs(position(timeline, 5) - 40) < 1e-6

    edited = call("set_keyframe_curve", save_id=timeline, frame=0,
                  ease_in=[0.25, 0], ease_out=[0.75, 0])
    expected = {"transition": "bezier", "ease_in": [0.25, 0], "ease_out": [0.75, 0]}
    assert edited == dict(expected, frame=0, save_id=timeline, changed=True), edited
    assert curves(timeline) == {0: expected, 10: default}
    assert abs(position(timeline, 5) - 10) < 1e-6
    before = call("get_app_state")
    before_timeline = call("get_timeline", save_id=timeline)
    for bad in (
        {"frame": 8, "transition": "linear"},
        {"frame": 0, "transition": "not-a-transition"},
        {"frame": 0, "ease_in": [-0.1, 1]},
        {"frame": 0, "ease_out": [1.1, 0]},
        {"frame": 0, "ease_in": [0.1, True]},
        {"frame": 0, "ease_in": [0.1]},
        {"frame": 0, "transition": "linear", "ease_in": [0.5, 0]},
        {"frame": 0},
    ):
        call("set_keyframe_curve", save_id=timeline, error=True, **bad)
        assert call("get_app_state") == before
        assert call("get_timeline", save_id=timeline) == before_timeline
    noop = call("set_keyframe_curve", save_id=timeline, frame=0,
                transition="bezier", ease_in=[0.25, 0], ease_out=[0.75, 0])
    assert noop["changed"] is False
    assert call("get_app_state") == before
    assert call("get_timeline", save_id=timeline) == before_timeline

    call("history_action", action="undo")
    assert curves(timeline) == {0: default, 10: default}
    assert abs(position(timeline, 5) - 40) < 1e-6
    call("history_action", action="redo")
    assert curves(timeline) == {0: expected, 10: default}
    assert abs(position(timeline, 5) - 10) < 1e-6

    partial = call("set_keyframe_curve", save_id=timeline, frame=0, ease_out=[0.75, 1.5])
    overshoot = dict(expected, ease_out=[0.75, 1.5])
    assert partial["changed"] is True
    assert curves(timeline) == {0: overshoot, 10: default}
    assert abs(position(timeline, 5) - 55) < 1e-6
    named = call("set_keyframe_curve", save_id=timeline, frame=0, transition="easeinquad")
    assert named["changed"] is True
    assert curves(timeline) == {0: dict(overshoot, transition="easeinquad"), 10: default}
    assert abs(position(timeline, 5) - 20) < 1e-6
    call("history_action", action="undo")
    assert curves(timeline) == {0: overshoot, 10: default}

    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    assert curves(timeline) == {0: overshoot, 10: default}
    assert abs(position(timeline, 0)) < 1e-6
    assert abs(position(timeline, 5) - 55) < 1e-6
    assert abs(position(timeline, 10) - 80) < 1e-6
print("native keyframe curve controls, interpolation, history and persistence verified")
