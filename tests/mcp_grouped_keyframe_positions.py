import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="grouped keyframe position regression test for a disposable editor")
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


def keys(sid):
    return {item["frame"]: item["values"] for item in
            call("get_timeline", save_id=sid)["keyframes"]}


def selected_keys(sid):
    return [item["frame"] for item in call("get_timeline", save_id=sid)["keyframes"]
            if item["selected"]]


def full_keys(sid):
    return call("get_timeline", save_id=sid)["keyframes"]


def authored(records):
    return {sid: [{k:v for k,v in item.items() if k != "selected"} for item in items]
            for sid, items in records.items()}


def target(sid, frame, position):
    return {"save_id": sid, "frame": frame, "position": position}


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-grouped-positions-") as tmp:
    call("project_action", action="new", name="grouped-positions", folder=tmp)
    a = call("create_object", type="cube", name="a")["save_id"]
    b = call("create_object", type="cube", name="b")["save_id"]
    other = call("create_object", type="cube", name="other")["save_id"]
    parent = call("create_object", type="cube", name="parent")["save_id"]
    child = call("create_object", type="cube", name="child", parent_save_id=parent)["save_id"]
    for i, sid in enumerate((a, b, other, parent, child)):
        call("set_keyframes", save_id=sid, keyframes=[
            {"frame": 0, "values": {"POS_X": i + 1, "POS_Y": i + 2, "POS_Z": i + 3, "ROT_Z": 20 + i}},
            {"frame": 10, "values": {"POS_X": i + 11, "POS_Y": i + 12, "POS_Z": i + 13, "ROT_Z": 30 + i}},
        ])

    call("set_keyframe_channel_curve", save_id=a, frame=0, channel="POS_X",
         ease_in=[.2,.1], ease_out=[.8,.9])
    call("select_timelines", save_ids=[other])
    call("set_playback", marker=6.5, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    ids = (a, b, other, parent, child)
    before = {sid: keys(sid) for sid in ids}
    full_before = {sid: full_keys(sid) for sid in ids}
    state = call("get_app_state")
    selection = {sid: selected_keys(sid) for sid in ids}
    assert state["selected_save_ids"] == [other] and state["timeline_marker"] == 6.5
    assert state["project_changed"] is False

    requested = [target(a, 0, [22, before[a][0]["POS_Y"], before[a][0]["POS_Z"]]),
                 target(b, 10, [55, 66, 77]), target(a, 10, [88, 99, 111])]
    def unchanged():
        assert {sid: keys(sid) for sid in ids} == before
        assert {sid: full_keys(sid) for sid in ids} == full_before
        assert call("get_app_state") == state
        assert {sid: selected_keys(sid) for sid in ids} == selection

    for invalid in (
        [requested[0], target(b, 99, [1, 2, 3])],
        [requested[0], target(a, 0, [2, 3, 4])],
        [requested[0], target(child, 0, [1, 2, 3])],
        [requested[0], target(parent, 0, [1, 2, 3])],
        [requested[0], target(b, 10, [1, True, 3])],
        [requested[0], target(b, 10, [1, 2])],
        [requested[0], dict(requested[1], unknown=True)],
        [],
    ):
        call("set_keyframe_positions", targets=invalid, error=True)
        unchanged()
    noop = [target(a, 0, [before[a][0]["POS_X"], before[a][0]["POS_Y"], before[a][0]["POS_Z"]])]
    result = call("set_keyframe_positions", targets=noop)
    assert result == {"changed": 0, "undo_grouped": True, "targets": [dict(noop[0], changed=False)]}, result
    unchanged()

    result = call("set_keyframe_positions", targets=requested)
    assert result == {"changed": 3, "undo_grouped": True,
                      "targets": [dict(item, changed=True) for item in requested]}, result
    legacy_result = result
    expected = {sid: {frame: dict(values) for frame, values in frames.items()}
                for sid, frames in before.items()}
    for item in requested:
        values = expected[item["save_id"]][item["frame"]]
        values.update(zip(("POS_X", "POS_Y", "POS_Z"), item["position"]))
    assert {sid: keys(sid) for sid in ids} == expected
    assert call("get_app_state") == dict(state, project_changed=True)
    assert {sid: selected_keys(sid) for sid in ids} == selection
    full_after = {sid: full_keys(sid) for sid in ids}
    for sid in ids:
        assert [{k:v for k,v in item.items() if k != "values"} for item in full_after[sid]] == [
                {k:v for k,v in item.items() if k != "values"} for item in full_before[sid]], sid

    result = call("set_keyframe_positions", targets=requested)
    assert result["changed"] == 0
    assert {sid: keys(sid) for sid in ids} == expected
    call("history_action", action="undo")
    assert {sid: full_keys(sid) for sid in ids} == full_before, "all three edits must undo together"
    call("history_action", action="redo")
    assert {sid: full_keys(sid) for sid in ids} == full_after
    legacy_saved = call("project_action", action="save")
    assert legacy_saved["saved"]
    legacy_native = {t["id"]:t for t in json.loads(Path(legacy_saved["path"]).read_bytes())["timelines"]}

    call("history_action", action="undo")
    assert {sid: full_keys(sid) for sid in ids} == full_before
    general = call("set_keyframe_transforms", targets=requested)
    assert general == legacy_result
    assert {sid: full_keys(sid) for sid in ids} == full_after
    assert call("get_app_state")["timeline_marker"] == state["timeline_marker"]
    call("select_timelines", save_ids=[parent])
    alternate_selection = call("get_app_state")["selected_save_ids"]
    assert parent in alternate_selection and a not in alternate_selection and b not in alternate_selection
    call("history_action", action="undo")
    assert authored({sid:full_keys(sid) for sid in ids}) == authored(full_before)
    assert call("get_app_state")["selected_save_ids"] == alternate_selection
    call("select_timelines", save_ids=[other])
    call("history_action", action="redo")
    assert {sid:full_keys(sid) for sid in ids} == full_after
    assert call("get_app_state")["selected_save_ids"] == [other]

    saved = call("project_action", action="save")
    shared_native = {t["id"]:t for t in json.loads(Path(saved["path"]).read_bytes())["timelines"]}
    for sid in ids:
        for field in ("keyframes", "default_values"):
            assert shared_native[sid].get(field) == legacy_native[sid].get(field), (sid,field)
    call("project_action", action="open", path=saved["path"])
    assert {sid: keys(sid) for sid in ids} == expected
print("native grouped keyframe positions, selection, history and persistence verified")
print("shared native transform history: legacy and general API exact existing keys, independent curve and native saved values verified")
