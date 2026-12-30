import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="grouped native timeline renames")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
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
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def snapshot(ids, persistent=False):
    result = {}
    for item in call("get_timelines", save_ids=ids, include_keyframes=True, include_children=False)["timelines"]:
        item.pop("selected", None)
        if persistent:
            item.pop("id", None)
        for key in item.get("keyframes", []):
            key.pop("selected", None)
            if persistent:
                key.pop("id", None)
        result[item["save_id"]] = item
    return result


def named(snapshot, names):
    return {sid: dict(item, name=names.get(sid, item["name"])) for sid, item in snapshot.items()}


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-grouped-rename-") as folder:
    call("project_action", action="new", name="grouped-rename", folder=folder)
    a = call("create_object", type="folder", name="a-original")["save_id"]
    b = call("create_object", type="cube", name="b-original", parent_save_id=a,
             values={"POS_X": 12, "POS_Z": 8})["save_id"]
    c = call("create_object", type="sphere", name="keep", values={"POS_Y": 20})["save_id"]
    d = call("create_object", type="camera", name="d-original",
             values={"POS_X": -96, "POS_Y": 0, "POS_Z": 48,
                     "ROT_X": -20, "ROT_Y": 0, "ROT_Z": 90})["save_id"]
    e = call("create_object", type="cube", name="e-original", values={"POS_Z": 8})["save_id"]
    ids = [a, b, c, d, e]
    call("set_playback", marker=0, playing=False)
    initial = snapshot(ids)
    assert initial[b]["parent_save_id"] == a
    assert initial[d]["world_pos"] == [-96, 0, 48], initial[d]
    call("rename_timeline", save_id=d, new_name="d-anchor")
    before = snapshot(ids)
    assert before == named(initial, {d: "d-anchor"})
    call("select_timelines", save_ids=[d])
    saved = call("project_action", action="save")
    assert saved["saved"] and not call("get_app_state")["project_changed"]

    targets = [{"save_id": a, "new_name": "same name"}, {"save_id": b, "new_name": "same name"},
               {"save_id": c, "new_name": "keep"}, {"save_id": e, "new_name": ""}]
    before_app = call("get_app_state")
    for invalid in (
        [targets[0], {"save_id": "missing-timeline", "new_name": "x"}],
        [targets[0], {"save_id": a, "new_name": "duplicate"}],
        [targets[0], {"save_id": b, "new_name": 123}],
        [targets[0], {"save_id": b, "new_name": "x", "extra": True}],
        [], "not an array",
    ):
        call("rename_timelines", targets=invalid, error=True)
        assert snapshot(ids) == before
        assert call("get_app_state") == before_app

    out = call("rename_timelines", targets=targets)
    assert out["undo_grouped"] and out["changed"] == 3, out
    assert [item["save_id"] for item in out["targets"]] == [a, b, c, e]
    assert [item["new_name"] for item in out["targets"]] == ["same name", "same name", "keep", ""]
    assert [item["changed"] for item in out["targets"]] == [True, True, False, True]
    e_display = out["targets"][3]["name"]
    after = named(before, {a: "same name", b: "same name", e: e_display})
    assert snapshot(ids) == after
    changed_app = call("get_app_state")
    assert changed_app["selected_save_ids"] == before_app["selected_save_ids"]
    assert changed_app["timeline_marker"] == before_app["timeline_marker"]
    assert changed_app["project_changed"]
    saved = call("project_action", action="save")
    assert saved["saved"]
    native = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    records = {item["id"]: item for item in native["timelines"]}
    assert records[a].get("name") == records[b].get("name") == "same name"
    assert records[e].get("name", "") == ""
    no_op = call("rename_timelines", targets=targets)
    assert no_op["changed"] == 0 and no_op["undo_grouped"]
    assert all(not item["changed"] for item in no_op["targets"])
    assert not call("get_app_state")["project_changed"]
    call("rename_timelines", targets=[targets[1], {"save_id": b, "new_name": "bad"}], error=True)
    assert snapshot(ids) == after and not call("get_app_state")["project_changed"]

    call("select_timelines", save_ids=[c])
    call("history_action", action="undo")
    assert snapshot(ids) == before, "one undo must restore all three changed names"
    call("select_timelines", save_ids=[a])
    call("history_action", action="undo")
    assert snapshot(ids) == initial, "second undo must reach previous single rename"
    call("select_timelines", save_ids=[b])
    call("history_action", action="redo")
    assert snapshot(ids) == before
    call("select_timelines", save_ids=[d])
    call("history_action", action="redo")
    assert snapshot(ids) == after, "one redo must restore all three grouped names"

    persistent = snapshot(ids, persistent=True)
    saved = call("project_action", action="save")
    assert saved["saved"]
    after_save = snapshot(ids, persistent=True)
    assert after_save == persistent, ("save changed live scene", after_save, persistent)
    call("project_action", action="open", path=saved["path"])
    reopened = snapshot(ids, persistent=True)
    for sid in ids:
        for key in sorted(set(persistent[sid]) | set(reopened[sid])):
            if persistent[sid].get(key) != reopened[sid].get(key):
                print("rename reopen diff", sid, key, "before", persistent[sid].get(key),
                      "after", reopened[sid].get(key), flush=True)
    if reopened != persistent:
        call("set_playback", marker=0, playing=False)
        refreshed = snapshot(ids, persistent=True)
        print("rename reopen marker refresh exact", refreshed == persistent, flush=True)
    assert reopened == persistent, "reopen changed persisted timeline data"
    native = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    records = {item["id"]: item for item in native["timelines"]}
    assert records[a].get("name") == records[b].get("name") == "same name"
    assert records[e].get("name", "") == ""

print("grouped timeline renames: exact one native undo/redo, no-op/invalid atomicity, selection and persistence")
