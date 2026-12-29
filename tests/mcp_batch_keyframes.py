import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="batch keyframe regression test for a disposable editor")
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


def keys(timeline):
    data = call("get_timeline", save_id=timeline)
    return {item["frame"]: item["values"] for item in data["keyframes"]}


def find_objects(node, save_id):
    if isinstance(node, dict):
        if node.get("id") == save_id:
            yield node
        for value in node.values():
            yield from find_objects(value, save_id)
    elif isinstance(node, list):
        for value in node:
            yield from find_objects(value, save_id)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-keyframes-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="batch-test", folder=tmp)
    parent = call("create_object", type="cube", name="target")["save_id"]
    child = call("create_object", type="cube", name="inherited selection", parent_save_id=parent)["save_id"]
    call("add_keyframe", save_id=parent, frame=0, values={"POS_X": 5, "POS_Y": 9})
    call("add_keyframe", save_id=parent, frame=20, values={"POS_X": 80, "ROT_Z": 25})
    call("add_keyframe", save_id=child, frame=0, values={"POS_X": 17})
    call("add_keyframe", save_id=child, frame=20, values={"POS_X": 19})

    saved = Path(call("project_action", action="save")["path"])
    document = json.loads(saved.read_text(encoding="utf-8"))
    children = list(find_objects(document, child))
    assert len(children) == 1, children
    children[0].setdefault("inherit", {})["select"] = True
    fixture = root / "inherit-select.miproject"
    fixture.write_text(json.dumps(document), encoding="utf-8")
    call("project_action", action="open", path=str(fixture))

    before_child = keys(child)
    before_parent = keys(parent)
    call("select_timelines", save_ids=[child])

    result = call("set_keyframes", save_id=parent, include_values=True, keyframes=[
        {"frame": 0, "values": {"POS_X": 7}},
        {"frame": 10, "values": {"POS_Z": 44}},
        {"frame": 20, "values": {"ROT_Z": 55}},
    ])
    assert result["completed"] == 3 and result["undo_grouped"] is False, result
    actual = keys(parent)
    assert [item["created"] for item in result["keyframes"]] == [False, True, False]
    assert {item["frame"]: item["values"] for item in result["keyframes"]} == actual
    assert sorted(actual) == [0, 10, 20], actual
    assert actual[0]["POS_X"] == 7
    assert actual[0]["POS_Y"] == before_parent[0]["POS_Y"] == 9
    assert actual[10]["POS_Z"] == 44
    assert actual[20]["ROT_Z"] == 55
    assert actual[20]["POS_X"] == before_parent[20]["POS_X"] == 80
    assert keys(child) == before_child, "inherited child was edited"

    call("history_action", action="undo")
    undone = keys(parent)
    assert undone[20]["ROT_Z"] == 25
    assert undone[0]["POS_X"] == 7 and undone[10]["POS_Z"] == 44, undone
    assert keys(child) == before_child

    before_app = call("get_app_state")
    before = keys(parent)
    call("set_keyframes", save_id=parent, error=True, keyframes=[
        {"frame": 0, "values": {"POS_X": 99}},
        {"frame": 30, "values": {"NOT_A_REAL_PROPERTY": 2}},
    ])
    assert keys(parent) == before and keys(child) == before_child
    assert call("get_app_state") == before_app

    call("set_keyframes", save_id=parent, error=True, keyframes=[
        {"frame": 0, "values": {"POS_X": 99}},
        {"frame": 0, "values": {"POS_Y": 1}},
    ])
    assert keys(parent) == before
    call("set_keyframes", save_id=parent, error=True, keyframes=[
        {"frame": 0, "values": {"POS_X": 99}},
        {"frame": 30, "values": {"POS_X": 4, "pos_x": 5}},
    ])
    call("set_keyframes", save_id=parent, error=True, include_values="yes", keyframes=[
        {"frame": 0, "values": {"POS_X": 99}},
    ])
    assert keys(parent) == before and keys(child) == before_child
    assert call("get_app_state") == before_app

    compact = call("set_keyframes", save_id=parent, keyframes=[
        {"frame": 20, "values": {"ROT_Z": 29, "pos_x": 81}},
    ])
    assert compact["completed"] == 1
    assert set(compact) == {"completed", "save_id", "undo_grouped", "keyframes"}
    assert set(compact["keyframes"][0]) == {"frame", "keyframe_id"}
    assert keys(parent)[20]["ROT_Z"] == 29 and keys(parent)[20]["POS_X"] == 81
    before_query = call("get_app_state")
    full = call("get_timeline", save_id=parent)
    assert "keyframe_page" not in full
    pages = []
    for offset in range(0, 3, 2):
        item = call("get_timeline", save_id=parent, keyframe_offset=offset, keyframe_limit=2)
        assert item["keyframe_page"] == {
            "offset": offset, "limit": 2, "total": 3,
            "next_offset": 2 if offset == 0 else None,
        }, item
        pages.extend(item["keyframes"])
        assert {k: v for k, v in item.items() if k not in ("keyframes", "keyframe_page")} == \
            {k: v for k, v in full.items() if k != "keyframes"}
    assert pages == full["keyframes"]
    end = call("get_timeline", save_id=parent, keyframe_offset=3)
    assert end["keyframes"] == [] and end["keyframe_page"] == {
        "offset": 3, "limit": 128, "total": 3, "next_offset": None,
    }, end
    distant = call("get_timeline", save_id=parent, keyframe_offset=2147483647, keyframe_limit=256)
    assert distant["keyframes"] == [] and distant["keyframe_page"]["next_offset"] is None
    zero = call("get_timeline", save_id=parent, keyframe_offset=0)
    assert zero["keyframes"] == full["keyframes"] and zero["keyframe_page"]["next_offset"] is None
    snapshot = call("get_timelines", save_ids=[parent, child], include_children=True,
                    keyframe_limit=1)
    assert snapshot["timelines"] == [
        call("get_timeline", save_id=sid, keyframe_limit=1) for sid in (parent, child)
    ]
    for invalid in ({"keyframe_offset": -1}, {"keyframe_offset": 0.5}, {"keyframe_offset": 2147483648},
                    {"keyframe_limit": 0}, {"keyframe_limit": 257}, {"keyframe_limit": "2"}):
        call("get_timeline", save_id=parent, error=True, **invalid)
    call("get_timelines", save_ids=[parent], include_keyframes=False, keyframe_limit=1, error=True)
    assert call("get_app_state") == before_query
    assert call("get_timeline", save_id=parent) == full
    print("batch results, inherited selection isolation, undo and read-only pagination verified")
