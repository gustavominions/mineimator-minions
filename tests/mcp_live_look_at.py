import argparse
import json
from pathlib import Path
import math
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native live Look-at target controller regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def timelines():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def pos(sid):
    return call("get_timeline", save_id=sid)["world_pos"]


def near(a, b):
    assert max(abs(x-y) for x, y in zip(a, b)) < 1e-5, (a, b)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-live-look-at-") as tmp:
    call("project_action", action="new", name="live-look-at", folder=tmp)
    owner = call("create_object", type="controller", name="aim-controller")["save_id"]
    child = call("create_object", type="cube", name="aim-marker", parent_save_id=owner,
                 values={"POS_Y": 4})["save_id"]
    call("set_playback", marker=0, playing=False)
    near(pos(owner), [0, 0, 0])
    near(pos(child), [0, 4, 0])
    query = call("configure_look_at", save_id=owner)
    assert query["supported"] and query["modifier_save_id"] is None
    before = timelines()
    call("configure_look_at", save_id=owner, target_position=[1, 2], error=True)
    call("configure_look_at", save_id=owner, target_save_id=child, error=True)
    call("configure_look_at", save_id=owner, target_position=[1, 2, 3], target_save_id=child, error=True)
    call("configure_look_at", save_id=owner, target_position=[1, 2, 3], blend=2, error=True)
    assert timelines() == before

    result = call("configure_look_at", save_id=owner, target_position=[12, 0, 0],
                  target_name="animated-target", angular_offset=[0, 0, 0], blend=1, frame=0)
    target = result["created_target_save_id"]
    modifier = result["modifier_save_id"]
    assert target and modifier and result["target_save_id"] == target
    assert timelines()[target]["name"] == "animated-target" and "parent_save_id" not in timelines()[target]
    near(pos(target), [12, 0, 0])
    call("add_keyframe", save_id=target, frame=20, values={"POS_X": 0, "POS_Y": 12, "POS_Z": 0, "TRANSITION": "linear"})
    call("set_timeline_values", save_id=target, frame=0, values={"TRANSITION": "linear"})
    for frame, expected in ((0, [4, 0, 0]), (10, [math.sqrt(8), math.sqrt(8), 0]), (20, [0, 4, 0])):
        call("set_playback", marker=frame)
        near(pos(child), expected)
        query = call("configure_look_at", save_id=owner)
        assert query["target_save_id"] == target and query["modifier_save_id"] == modifier and query["blend"] == 1

    other = call("create_object", type="controller", name="other")["save_id"]
    call("configure_look_at", save_id=other, target_save_id=owner, frame=0)
    call("set_playback", marker=0)
    before = timelines()
    call("configure_look_at", save_id=owner, target_save_id=other, error=True)
    assert timelines() == before
    assert call("configure_look_at", save_id=owner)["target_save_id"] == target

    result = call("configure_look_at", save_id=owner, blend=0, frame=0)
    assert result["modifier_save_id"] == modifier and result["blend"] == 0
    assert len(call("list_modifiers", save_id=owner)["modifiers"]) == 1
    call("set_playback", marker=0)
    near(pos(child), [0, 4, 0])
    call("history_action", action="undo")
    call("set_playback", marker=0)
    near(pos(child), [4, 0, 0])
    assert call("configure_look_at", save_id=owner)["blend"] == 1

    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    document = json.loads(scene.read_bytes())
    stored = next(t for t in document["timelines"] if t["id"] == modifier)["keyframes"]["0"]
    assert stored["LOOK_AT_TARGET"] == target and stored.get("LOOK_AT_BLEND", 1) == 1
    assert call("project_action", action="open", path=str(scene))["loaded"]
    call("set_playback", marker=10)
    near(pos(child), [math.sqrt(8), math.sqrt(8), 0])
    assert call("configure_look_at", save_id=owner)["modifier_save_id"] == modifier
    print("live Look-at controller target, animated tracking, cycle rejection, native history and persistence passed")
