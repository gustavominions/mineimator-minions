import argparse
import copy
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native animated rotation limit edit regression")
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(name, /, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    request = urllib.request.Request(url, data, headers={
        "Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=60) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return json.loads(result["content"][0]["text"])


def timeline(sid):
    return call("get_timeline", save_id=sid)


def keys(sid):
    return {row["frame"]: {k: v for k, v in row.items() if k not in ("id", "selected")}
            for row in timeline(sid)["keyframes"]}


def rotation(sid, frame):
    return keys(sid)[frame]["values"]["ROT_X"]


def edit(sid, frame, values):
    result = call("set_timeline_values", save_id=sid, frame=frame, values=values)
    assert result["save_id"] == sid and result["frame"] == frame and set(result["applied"]) == set(values), result


def save():
    result = call("project_action", action="save")
    assert result["saved"] and not call("get_app_state")["project_changed"], result
    return Path(result["path"])


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-crossed-limits-") as folder:
    call("project_action", action="new", name="crossed-limits", folder=folder)
    target = call("create_object", type="cube", name="animated limit target")["save_id"]
    other = call("create_object", type="cube", name="independent control")["save_id"]
    for sid, frames in [(target, [(0, 5, 3), (12, 10, 7)]),
                        (other, [(0, 15, 13), (12, 20, 17)])]:
        for frame, rot, y in frames:
            edit(sid, frame, {"ROT_X": rot, "POS_Y": y, "TRANSITION": "linear"})
    rot_mod = call("add_modifier", save_id=target, modifier="limit_rot")["modifier_save_id"]
    pos_mod = call("add_modifier", save_id=target, modifier="limit_pos")["modifier_save_id"]
    assert rot_mod != pos_mod and rot_mod not in (target, other)
    for frame, limit, pos in [(0, 30, 40), (12, 120, 60)]:
        edit(rot_mod, frame, {"LIMIT_ROT_MAX_ENABLED_X": True, "LIMIT_ROT_MAX_X": limit,
                              "TRANSITION": "linear"})
        edit(pos_mod, frame, {"LIMIT_POS_MAX_ENABLED_X": True, "LIMIT_POS_MAX_X": pos,
                              "TRANSITION": "linear"})
    assert {row["save_id"] for row in call("list_modifiers", save_id=target)["modifiers"]} == {rot_mod, pos_mod}

    def sample(frame, expected_rot=None, expected_pos=None):
        state = call("set_playback", marker=frame, playing=False)
        assert state["timeline_marker"] == frame and not state["timeline_playing"], state
        maxrot, maxpos = (30, 40) if frame == 0 else (120, 60)
        values = timeline(target)["values"]
        rvalues, pvalues = timeline(rot_mod)["values"], timeline(pos_mod)["values"]
        print("animated limits", frame, values.get("LIMIT_ROT_MAX_X"), rvalues.get("LIMIT_ROT_MAX_X"),
              values.get("LIMIT_POS_MAX_X"), pvalues.get("LIMIT_POS_MAX_X"), values.get("ROT_X"), flush=True)
        assert values["LIMIT_ROT_MAX_ENABLED_X"] and rvalues["LIMIT_ROT_MAX_ENABLED_X"]
        assert values["LIMIT_POS_MAX_ENABLED_X"] and pvalues["LIMIT_POS_MAX_ENABLED_X"]
        assert values["LIMIT_ROT_MAX_X"] == rvalues["LIMIT_ROT_MAX_X"] == maxrot
        assert values["LIMIT_POS_MAX_X"] == pvalues["LIMIT_POS_MAX_X"] == maxpos
        if expected_rot is not None:
            assert values["ROT_X"] == expected_rot, (frame, values)
        if expected_pos is not None:
            assert values["POS_X"] == expected_pos, (frame, values)

    def snapshot():
        return {sid: keys(sid) for sid in (target, other, rot_mod, pos_mod)}

    def changed(base, edits):
        expected = copy.deepcopy(base)
        for frame, value in edits.items():
            expected[target][frame]["values"]["ROT_X"] = value
        return expected

    def select_control():
        call("select_timelines", save_ids=[other])
        assert call("get_app_state")["selected_save_ids"] == [other]

    def persisted(path):
        document = json.loads(path.read_bytes())
        rows = {row["id"]: {"defaults": row.get("default_values"), "keys": row["keyframes"]}
                for row in document["timelines"] if row["id"] in (target, other, rot_mod, pos_mod)}
        assert set(rows) == {target, other, rot_mod, pos_mod}
        return rows

    def reopen(path, expected):
        rows = persisted(path)
        assert call("project_action", action="open", path=str(path))["loaded"]
        for frame, maxrot, maxpos in [(0, 30, 40), (12, 120, 60)]:
            values=expected[target][frame]["values"]
            pos=values.get("POS_X")
            sample(frame, min(values["ROT_X"], maxrot), None if pos is None else min(pos,maxpos))
        for sid in (target, other, rot_mod, pos_mod):
            actual = keys(sid)
            assert set(actual) == set(expected[sid]), (sid, actual, expected[sid])
            for frame, row in actual.items():
                for channel in ("ROT_X", "POS_X", "POS_Y", "LIMIT_ROT_MAX_ENABLED_X", "LIMIT_ROT_MAX_X",
                                "LIMIT_POS_MAX_ENABLED_X", "LIMIT_POS_MAX_X", "TRANSITION"):
                    assert row["values"].get(channel) == expected[sid][frame]["values"].get(channel), (sid, frame, channel)
                assert row.get("curve") == expected[sid][frame].get("curve")
        assert not call("get_app_state")["project_changed"]
        assert persisted(save()) == rows

    sample(12, 10)
    sample(0, 5)
    initial = snapshot()
    assert rotation(target, 0) == 5 and rotation(target, 12) == 10
    save()
    select_control()
    edit(target, 12, {"ROT_X": 90})
    forward = changed(initial, {12: 90})
    actual_forward = rotation(target, 12)
    print("crossed limit forward requested=90 destination_max=120 authored=", actual_forward, flush=True)
    assert snapshot() == forward, (snapshot(), forward)
    sample(12, 90)
    select_control()
    edit(target, 0, {"ROT_X": 90})
    reverse = changed(forward, {0: 30})
    actual_reverse = rotation(target, 0)
    print("crossed limit reverse requested=90 destination_max=30 authored=", actual_reverse, flush=True)
    assert snapshot() == reverse, (snapshot(), reverse)
    sample(0, 30)
    assert call("get_app_state")["project_changed"]
    call("history_action", action="undo")
    assert snapshot() == forward
    call("history_action", action="undo")
    assert snapshot() == initial
    call("history_action", action="redo")
    assert snapshot() == forward
    call("history_action", action="redo")
    assert snapshot() == reverse
    reopen(save(), reverse)
    print("native crossed limit serial edits use destination rotation limits, exact undo redo and persistence verified", flush=True)

    sample(0, 30)
    edit(target, 0, {"ROT_X": 5})
    sample(12, 90)
    edit(target, 12, {"ROT_X": 10})
    sample(0, 5)
    batch_initial = snapshot()
    save()
    select_control()
    result = call("set_keyframes", save_id=target, include_values=True,
                  keyframes=[{"frame": 12, "values": {"ROT_X": 70}},
                             {"frame": 0, "values": {"ROT_X": 80}}])
    assert result["completed"] == 2 and not result["undo_grouped"] and [row["frame"] for row in result["keyframes"]] == [12, 0], result
    actual_batch = [row["values"]["ROT_X"] for row in result["keyframes"]]
    print("crossed limit batch requested=[70,80] destination_max=[120,30] authored=", actual_batch, flush=True)
    assert actual_batch == [70, 30] and snapshot() == changed(batch_initial, {12: 70, 0: 30}), result
    batch_final = snapshot()
    call("history_action", action="undo")
    assert snapshot() == changed(batch_initial, {12: 70})
    call("history_action", action="undo")
    assert snapshot() == batch_initial
    call("history_action", action="redo")
    assert snapshot() == changed(batch_initial, {12: 70})
    call("history_action", action="redo")
    assert snapshot() == batch_final
    reopen(save(), batch_final)
    print("native crossed limit batch uses each destination rotation limit, native history and persistence verified", flush=True)

    sample(0, 30)
    before_position=snapshot()
    select_control()
    edit(target, 12, {"POS_X": 55})
    position_forward=copy.deepcopy(before_position)
    position_forward[target][12]["values"]["POS_X"]=55
    assert snapshot()==position_forward, (snapshot(),position_forward)
    sample(12, 70, 55)
    select_control()
    edit(target, 0, {"POS_X": 55})
    position_reverse=copy.deepcopy(position_forward)
    position_reverse[target][0]["values"]["POS_X"]=40
    assert snapshot()==position_reverse, (snapshot(),position_reverse)
    sample(0, 30, 40)
    call("history_action", action="undo")
    assert snapshot()==position_forward
    call("history_action", action="undo")
    assert snapshot()==before_position
    call("history_action", action="redo")
    assert snapshot()==position_forward
    call("history_action", action="redo")
    assert snapshot()==position_reverse
    reopen(save(),position_reverse)
    print("native crossed position limit edits preserve independent rotation and modifier keys, history and persistence verified",flush=True)
