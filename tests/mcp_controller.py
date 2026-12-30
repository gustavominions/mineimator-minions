import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native transform controller hierarchy and constraint regression")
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


def timelines():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def pos(sid):
    return call("get_timeline", save_id=sid)["world_pos"]


def near(a, b):
    assert max(abs(x-y) for x, y in zip(a, b)) < 1e-6, (a, b)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-controller-") as tmp:
    call("project_action", action="new", name="controller", folder=tmp)
    parent = call("create_object", type="folder", name="parent")["save_id"]
    unrelated = call("create_object", type="cube", name="unrelated")["save_id"]
    call("select_timelines", save_ids=[unrelated])
    created = call("create_object", type="controller", name="nested-controller", parent_save_id=parent)
    nested = created["save_id"]
    parent_details = call("get_timeline", save_id=parent)
    assert created["type_id"] == parent_details["type_id"] and created["type"] == parent_details["type"], (created, parent_details)
    assert created.get("parent_save_id") == parent, (created, parent, timelines())
    assert created["name"] == "nested-controller"
    assert "parent_save_id" not in timelines()[unrelated]
    call("history_action", action="undo")
    assert nested not in timelines() and timelines()[unrelated]["selected"]
    call("select_timelines", save_ids=[parent])
    call("history_action", action="redo")
    actual = timelines()
    assert actual[nested]["parent_save_id"] == parent and actual[nested]["name"] == "nested-controller"
    assert "parent_save_id" not in actual[unrelated] and "parent_save_id" not in actual[parent]

    before = timelines()
    call("create_object", type="null", name="invalid", values={"POS_X": "bad"}, error=True)
    call("create_object", type="controller", name="invalid", values={"CAM_FOV": 30}, error=True)
    assert timelines() == before

    target = call("create_object", type="null", name="motion-target")["save_id"]
    controller = call("create_object", type="controller", name="follow-target")["save_id"]
    child = call("create_object", type="cube", name="attached-child", parent_save_id=controller,
                 values={"POS_X": 3, "POS_Z": 2})["save_id"]
    for frame, x in ((0, 10), (20, 30)):
        call("add_keyframe", save_id=target, frame=frame, values={"POS_X": x, "POS_Y": 4, "POS_Z": 6,
                                                                "TRANSITION": "linear"})
    call("set_playback", marker=0, playing=False)
    near(pos(controller), [0, 0, 0])
    near(pos(child), [3, 0, 2])
    before = timelines()
    call("add_modifier", save_id=controller, modifier="ik", error=True)
    call("add_modifier", save_id=controller, modifier="copy_pos", values={"POS_TARGET": child}, error=True)
    call("add_modifier", save_id=controller, modifier="copy_pos", values={"POS_X": 9}, error=True)
    assert timelines() == before

    result = call("add_modifier", save_id=controller, modifier="copy_pos")
    modifier = result["modifier_save_id"]
    call("set_timeline_values", save_id=modifier, frame=0, values={
        "POS_TARGET": target, "COPY_POS_BLEND": 1,
        "COPY_POS_X": True, "COPY_POS_Y": True, "COPY_POS_Z": True,
        "COPY_POS_CHILD": False, "COPY_POS_OFFSET_X": 0, "COPY_POS_OFFSET_Y": 0, "COPY_POS_OFFSET_Z": 0,
    })
    for frame, x in ((0, 10), (10, 20), (20, 30)):
        call("set_playback", marker=frame)
        near(pos(controller), [x, 4, 6])
        near(pos(child), [x+3, 4, 8])
    call("set_timeline_flags", save_id=modifier, hide=True)
    call("set_playback", marker=10)
    near(pos(controller), [0, 0, 0])
    near(pos(child), [3, 0, 2])
    call("history_action", action="undo")
    call("set_playback", marker=10)
    near(pos(controller), [20, 4, 6])
    near(pos(child), [23, 4, 8])

    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    document = json.loads(scene.read_bytes())
    nested_native = next(t for t in document["timelines"] if t["id"] == nested)
    assert nested_native["type"] == "folder" and nested_native["parent"] == parent, nested_native
    assert next(t for t in document["timelines"] if t["id"] == modifier)["keyframes"]["0"]["POS_TARGET"] == target
    assert call("project_action", action="open", path=str(scene))["loaded"]
    call("set_playback", marker=10)
    near(pos(controller), [20, 4, 6])
    near(pos(child), [23, 4, 8])
    assert call("list_modifiers", save_id=controller)["modifiers"][0]["save_id"] == modifier
    assert timelines()[nested]["parent_save_id"] == parent
    print("native folder controller creation history, constraint hierarchy, hide undo and save/reopen passed")
