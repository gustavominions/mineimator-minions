import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def raw(name, args, error=False):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError")) == error, (name, args, result)
    return result


def call(name, /, **args):
    return json.loads(raw(name, args)["content"][0]["text"])



def scene():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def parent(sid, expected):
    assert scene()[sid].get("parent_save_id", "root") == expected, scene()[sid]


def keyframes(sid, persistent=False):
    keys = call("get_timeline", save_id=sid)["keyframes"]
    if persistent:
        return [{k: v for k, v in key.items() if k not in ("id", "selected")} for key in keys]
    return keys


def positions(sids):
    result = {}
    for frame in (0, 5, 10, 20):
        call("set_playback", marker=frame, playing=False)
        result[frame] = [call("get_timeline", save_id=sid)["world_pos"] for sid in sids]
    return result


def equal_positions(a, b):
    assert a.keys() == b.keys()
    for frame in a:
        for p, q in zip(a[frame], b[frame]):
            assert max(abs(x-y) for x,y in zip(p,q)) < 1e-6, (frame,p,q)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-reparent-") as tmp:
    call("project_action", action="new", name="link", folder=tmp)
    a = call("create_object", type="controller", name="a", values={"POS_X": 10, "POS_Y": 4})["save_id"]
    b = call("create_object", type="controller", name="b", values={"POS_X": -20, "POS_Y": 7})["save_id"]
    first = call("create_object", type="cube", name="first", parent_save_id=a)["save_id"]
    obj = call("create_object", type="cube", name="animated", parent_save_id=a)["save_id"]
    last = call("create_object", type="cube", name="last", parent_save_id=a)["save_id"]
    child = call("create_object", type="cube", name="child", parent_save_id=obj, values={"POS_Y": 5})["save_id"]
    unrelated = call("create_object", type="cube", name="unrelated")["save_id"]
    for frame, x, rot in ((0, 3, 0), (20, 15, 40)):
        call("add_keyframe", save_id=obj, frame=frame, values={"POS_X": x, "POS_Z": 2, "ROT_Z": rot, "TRANSITION": "linear"})

    base = positions([obj, child, unrelated])
    call("select_timelines", save_ids=[unrelated])
    keys = keyframes(obj)
    child_order = [sid for sid, t in scene().items() if t.get("parent_save_id") == a]
    assert child_order == [first, obj, last], child_order
    parent(obj, a)
    assert call("set_timeline_parent", save_id=obj, parent_save_id=b, space="world")["save_id"] == obj
    parent(obj, b)
    equal_positions(base, positions([obj, child, unrelated]))
    shifted_keys = keyframes(obj)
    assert len(shifted_keys) == len(keys)
    for old, new in zip(keys, shifted_keys):
        assert old["id"] == new["id"] and old["frame"] == new["frame"] and old["curve"] == new["curve"]
        assert new["values"].get("POS_X", 0) - old["values"].get("POS_X", 0) == 30, (old,new)
    assert scene()[unrelated]["selected"] and not scene()[obj]["selected"]
    assert call("history_action", action="undo")["ok"]
    parent(obj, a)
    assert keyframes(obj) == keys, (keys,keyframes(obj))
    assert [sid for sid,t in scene().items() if t.get("parent_save_id") == a] == child_order
    equal_positions(base, positions([obj, child, unrelated]))
    call("select_timelines", save_ids=[last])
    assert call("history_action", action="redo")["ok"]
    parent(obj, b)
    assert keyframes(obj) == shifted_keys
    parent(last, a)
    equal_positions(base, positions([obj, child, unrelated]))

    call("set_timeline_parent", save_id=obj, parent_save_id=a, space="local")
    parent(obj, a)
    assert keyframes(obj) == shifted_keys
    local = positions([obj, child, unrelated])
    for frame in base:
        for index in (0,1):
            assert abs(local[frame][index][0] - base[frame][index][0] - 30) < 1e-6
            assert abs(local[frame][index][1] - base[frame][index][1] + 3) < 1e-6
    assert call("history_action", action="undo")["ok"]
    parent(obj, b)
    equal_positions(base, positions([obj, child, unrelated]))

    rotating = call("create_object", type="controller", name="rotating", values={"ROT_Z": 12})["save_id"]
    future = call("create_object", type="controller", name="future")["save_id"]
    modifier = call("add_modifier", save_id=future, modifier="copy_pos")["modifier_save_id"]
    call("set_timeline_values", save_id=modifier, frame=20, values={"POS_TARGET": obj, "COPY_POS_BLEND": 1})
    call("set_playback", marker=0, playing=False)
    snapshot = scene()
    for target, space in ((child, "local"), (obj, "local"), (rotating, "world"), (future, "local")):
        raw("set_timeline_parent", {"save_id": obj, "parent_save_id": target, "space": space}, error=True)
        assert scene() == snapshot
    raw("set_timeline_parent", {"save_id": obj, "parent_save_id": a, "space": "invalid"}, error=True)
    assert scene() == snapshot

    call("set_playback", marker=20, playing=False)
    persistent_keys = keyframes(obj, persistent=True)
    saved = call("project_action", action="save")
    assert saved["saved"]
    path = Path(saved["path"])
    record = next(t for t in json.loads(path.read_bytes())["timelines"] if t["id"] == obj)
    assert record["parent"] == b, record
    assert call("project_action", action="open", path=str(path))["loaded"]
    parent(obj, b)
    assert keyframes(obj,persistent=True) == persistent_keys
    equal_positions(base, positions([obj, child, unrelated]))

    rig = call("create_object", type="controller", name="pole dependency rig")["save_id"]
    previous = scene()
    character = call("create_object", type="character", name="pole dependency character", parent_save_id=rig)["save_id"]
    parts = [sid for sid in scene() if sid not in previous and sid != character]
    limb = next(sid for sid in parts if call("configure_ik", save_id=sid)["ik_supported"])
    origin = call("get_timeline", save_id=limb)["world_pos"]
    endpoint = call("create_object", type="controller", name="independent endpoint",
                    values={"POS_X": origin[0]+2, "POS_Y": origin[1]+3, "POS_Z": origin[2]-6})["save_id"]
    pole = call("create_object", type="controller", name="future pole",
                values={"POS_X": origin[0]+8, "POS_Y": origin[1]-5, "POS_Z": origin[2]-2})["save_id"]
    spare = call("create_object", type="controller", name="independent child")["save_id"]
    ik = call("configure_ik", save_id=limb, frame=0, ik_target_save_id=endpoint, ik_blend=.5)["ik_modifier_save_id"]
    call("configure_ik", save_id=limb, frame=20, ik_target_angle_save_id=pole)
    call("set_playback", marker=0, playing=False)
    detail = call("get_timeline", save_id=ik)
    assert detail["values"].get("IK_TARGET_ANGLE") != pole, detail
    assert next(k for k in detail["keyframes"] if k["frame"] == 20)["values"]["IK_TARGET_ANGLE"] == pole, detail
    call("set_timeline_parent", save_id=spare, parent_save_id=limb, space="local")
    parent(spare, limb)
    assert call("history_action", action="undo")["ok"]
    parent(spare, "root")
    snapshot = scene()
    raw("set_timeline_parent", {"save_id": pole, "parent_save_id": limb, "space": "local"}, error=True)
    assert scene() == snapshot
    parent(pole, "root")

print("native explicit reparent: local/world animated keys, child transforms, sibling order, independent undo/redo, authored IK pole cycle validation and save/reopen passed")
