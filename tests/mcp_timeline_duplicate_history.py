import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="timeline duplicate history regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return json.loads(result["content"][0]["text"])


def timelines():
    return {item["save_id"]: item for item in call("list_timelines")["timelines"]}


def selection(items):
    return {sid for sid, item in items.items() if item["selected"]}


def snapshot(ids):
    result = call("get_timelines", save_ids=sorted(ids), include_keyframes=True)["timelines"]
    state = {}
    for item in result:
        state[item["save_id"]] = {
            key: item[key] for key in ("name", "type", "hide", "lock", "ghost",
                                       "world_pos", "values", "keyframe_count", "animated")
        } | {
            "parent": item.get("parent_save_id"),
            "keyframes": [(key["frame"], key["values"]) for key in item["keyframes"]]
        }
    return state


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-timeline-duplicate-") as tmp:
    call("project_action", action="new", folder=tmp, name="duplicate-history")
    a = call("create_object", type="folder", name="duplicate-root")["save_id"]
    child = call("create_object", type="cube", name="duplicate-child", parent_save_id=a)["save_id"]
    b = call("create_object", type="cube", name="unrelated")["save_id"]
    call("set_timeline_values", save_id=a, frame=0, values={"POS_X": 17})
    call("set_timeline_values", save_id=child, frame=0, values={"POS_Z": 12})
    call("set_timeline_values", save_id=child, frame=7, values={"POS_Z": 29})
    call("set_timeline_values", save_id=b, frame=0, values={"POS_X": -84})
    call("set_timeline_values", save_id=b, frame=7, values={"POS_X": -66})
    call("set_playback", marker=0, playing=False)
    original_ids = set(timelines())
    original = snapshot({a, child, b})
    assert original[child]["parent"] == a
    assert original[b]["parent"] is None

    call("select_timelines", save_ids=[a])
    call("duplicate_timeline", save_id=a)
    duplicated = timelines()
    duplicate_ids = set(duplicated) - original_ids
    assert len(duplicate_ids) == 2, duplicated
    roots = [sid for sid in duplicate_ids if not duplicated[sid].get("parent_save_id")]
    assert len(roots) == 1, duplicated
    root = roots[0]
    copied_child = next(sid for sid in duplicate_ids if sid != root)
    assert duplicated[copied_child]["parent_save_id"] == root, duplicated
    duplicate_state = snapshot(duplicate_ids)
    assert duplicate_state[copied_child]["keyframes"] == original[child]["keyframes"]
    assert duplicate_state[root]["values"] == original[a]["values"]
    assert snapshot({a, child, b}) == original
    duplicate_selection = selection(duplicated)
    assert root in duplicate_selection and duplicate_selection <= duplicate_ids, duplicated

    call("select_timelines", save_ids=[b])
    call("history_action", action="undo")
    undone = timelines()
    assert set(undone) == original_ids, ("undo after unrelated selection lost original or retained duplicate", sorted(original_ids-set(undone)), sorted(set(undone)-original_ids))
    assert selection(undone) == {a}, undone
    assert snapshot({a, child, b}) == original

    call("select_timelines", save_ids=[])
    call("history_action", action="redo")
    redone = timelines()
    assert set(redone) == original_ids | duplicate_ids, ("redo after deselection", redone)
    assert selection(redone) == duplicate_selection, redone
    assert snapshot(duplicate_ids) == duplicate_state
    assert snapshot({a, child, b}) == original

    call("select_timelines", save_ids=[])
    call("history_action", action="undo")
    undone = timelines()
    assert set(undone) == original_ids and selection(undone) == {a}, undone
    assert snapshot({a, child, b}) == original

    call("select_timelines", save_ids=[b])
    call("history_action", action="redo")
    redone = timelines()
    assert set(redone) == original_ids | duplicate_ids, ("redo after unrelated selection", redone)
    assert selection(redone) == duplicate_selection, redone
    assert snapshot(duplicate_ids) == duplicate_state
    assert snapshot({a, child, b}) == original

    saved = call("project_action", action="save")
    assert saved["saved"], saved
    path = Path(saved["path"])
    assert path.is_file(), path
    call("project_action", action="open", path=str(path))
    call("set_playback", marker=0, playing=False)
    assert set(timelines()) == original_ids | duplicate_ids
    assert snapshot(duplicate_ids) == duplicate_state
    assert snapshot({a, child, b}) == original

print("timeline duplicate history preserves original and duplicate subtrees across unrelated selection, undo, redo, and reload")
