import argparse
import json
import math
import urllib.request
import uuid


parser = argparse.ArgumentParser(description="scene tool regression test for a disposable running editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
created = []


def rpc(method, params):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": method, "params": params}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=30) as response:
        result = json.load(response)
    assert "error" not in result, result
    return result["result"]


def call(name, /, *, error=False, **args):
    result = rpc("tools/call", {"name": name, "arguments": args})
    assert result.get("isError", False) == error, (name, args, result)
    if error:
        return result
    return json.loads(result["content"][0]["text"])


def call_batch(*calls):
    global rid
    requests = []
    for name, args, error in calls:
        rid += 1
        requests.append({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                         "params":{"name":name,"arguments":args}})
    req = urllib.request.Request(url, json.dumps(requests).encode(),
                                 headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=30) as response:
        replies = json.load(response)
    by_id = {reply["id"]:reply for reply in replies}
    assert len(by_id) == len(replies) == len(requests), replies
    results = []
    for request, (_, _, error) in zip(requests,calls):
        reply = by_id[request["id"]]
        assert "error" not in reply, reply
        result = reply["result"]
        assert result.get("isError", False) == error, (request,result)
        results.append(result if error else json.loads(result["content"][0]["text"]))
    return results


def assert_state_equal(before, after):
    assert before == after, {key:(before.get(key,"<missing>"),after.get(key,"<missing>"))
        for key in before.keys() | after.keys()
        if key not in before or key not in after or before[key] != after[key]}


def create(type, name, **kwargs):
    result = call("create_object", type=type, name=name, **kwargs)
    sid = result["save_id"]
    assert sid not in created, result
    created.append(sid)
    return sid


prefix = "mcp-test-" + uuid.uuid4().hex[:10]
assert call("get_app_state")["assets_ready"]

try:
    folder = create("folder", prefix)
    sibling = create("folder", prefix + "-sibling")
    cube = create("cube", prefix + "-cube", parent_save_id=folder)
    assert call("get_timeline", save_id=cube)["parent_save_id"] == folder
    assert call("get_timeline", save_id=sibling)["name"] == prefix + "-sibling"

    call("set_timeline_parent", save_id=folder, parent_save_id=folder, error=True)
    call("set_timeline_parent", save_id=folder, parent_save_id=cube, error=True)
    call("set_timeline_parent", save_id=cube, parent_save_id="invalid-parent", error=True)
    assert call("get_timeline", save_id=cube)["parent_save_id"] == folder

    targets = [folder, sibling, cube]
    call("select_timelines", save_ids=[folder, sibling])
    selected = [call("get_timeline", save_id=sid)["selected"] for sid in targets]

    missing = prefix + "-not-present"
    calls = [
        ("get_app_state", {}), ("list_timelines", {}),
        ("select_timelines", {"save_ids": [sibling, missing]}),
        ("select_timelines", {"save_ids": [missing]}),
        ("select_timelines", {"save_ids": [sibling, 7]}),
        ("get_app_state", {}), ("list_timelines", {}),
    ]
    payload = []
    for name, arguments in calls:
        rid += 1
        payload.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                        "params": {"name": name, "arguments": arguments}})
    req = urllib.request.Request(url, data=json.dumps(payload).encode(),
                                 headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=30) as response:
        replies = json.load(response)
    replies = {reply["id"]: reply for reply in replies}
    assert len(replies) == len(payload), replies
    results = [replies[entry["id"]]["result"] for entry in payload]
    assert all(results[i].get("isError", False) for i in (2, 3, 4)), results
    assert missing in results[2]["content"][0]["text"] and missing in results[3]["content"][0]["text"]
    def decoded(index):
        result = results[index]
        assert not result.get("isError", False), result
        return json.loads(result["content"][0]["text"])
    assert decoded(0) == decoded(5), (decoded(0), decoded(5))
    assert decoded(1) == decoded(6), (decoded(1), decoded(6))
    assert call("select_timelines", save_ids=[sibling, sibling])["selected_count"] == 1
    assert [item["save_id"] for item in call("list_timelines")["timelines"] if item["selected"]] == [sibling]
    assert call("select_timelines", save_ids=[])["selected_count"] == 0
    assert not any(item["selected"] for item in call("list_timelines")["timelines"])
    assert call("select_timelines", save_ids=[sibling])["selected_count"] == 1
    assert call("select_timelines")["selected_count"] == 0
    assert not any(item["selected"] for item in call("list_timelines")["timelines"])
    call("select_timelines", save_ids=[folder, sibling])
    assert [call("get_timeline", save_id=sid)["selected"] for sid in targets] == selected
    print("selection requests validated atomically")

    def assert_names(expected):
        names = [call("get_timeline", save_id=sid)["name"] for sid in targets]
        assert names == expected, names

    original = [prefix, prefix + "-sibling", prefix + "-cube"]
    cube_name = prefix + "-cube-renamed"
    sibling_name = prefix + "-sibling-renamed"
    call("rename_timeline", save_id=cube, new_name=cube_name)
    assert_names([prefix, original[1], cube_name])
    call("rename_timeline", save_id=sibling, new_name=sibling_name)
    assert_names([prefix, sibling_name, cube_name])
    assert [call("get_timeline", save_id=sid)["selected"] for sid in targets] == selected
    call("rename_timeline", save_id=sibling, new_name=sibling_name)
    call("history_action", action="undo")
    assert_names([prefix, original[1], cube_name])
    call("history_action", action="undo")
    assert_names(original)
    call("history_action", action="redo")
    assert_names([prefix, original[1], cube_name])
    call("history_action", action="redo")
    assert_names([prefix, sibling_name, cube_name])

    call("select_timelines", save_ids=[folder, sibling])
    selected = [call("get_timeline", save_id=sid)["selected"] for sid in targets]
    flag_keys = ("hide", "lock", "ghost")

    def flags():
        states = [call("get_timeline", save_id=sid) for sid in targets]
        return [tuple(item[key] for key in flag_keys) for item in states]

    def assert_flags(expected):
        actual = flags()
        assert actual == expected, (actual, expected)

    original_flags = flags()
    f0, s0, c0 = original_flags
    f1 = (not f0[0], f0[1], f0[2])
    f2 = (f1[0], not f0[1], f0[2])
    f3 = (f2[0], f2[1], not f0[2])
    s1 = (not s0[0], s0[1], s0[2])
    flag_history = [original_flags, [f1, s0, c0], [f2, s0, c0], [f3, s0, c0], [f3, s1, c0]]

    call("set_timeline_flags", save_id=folder, **dict(zip(flag_keys, f3)))
    assert_flags(flag_history[3])
    call("set_timeline_flags", save_id=sibling, hide=s1[0])
    assert_flags(flag_history[4])
    assert [call("get_timeline", save_id=sid)["selected"] for sid in targets] == selected

    call("set_timeline_flags", save_id=sibling, hide=s1[0])
    call("set_timeline_flags", save_id=sibling, hide=s0[0], lock="false", error=True)
    assert_flags(flag_history[4])

    for expected in reversed(flag_history[:-1]):
        call("history_action", action="undo")
        assert_flags(expected)
    for expected in flag_history[1:]:
        call("history_action", action="redo")
        assert_flags(expected)
    for expected in reversed(flag_history[:-1]):
        call("history_action", action="undo")
        assert_flags(expected)

    a = call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 3})
    b = call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 5})
    assert a["keyframe_id"] == b["keyframe_id"]
    c = call("set_timeline_values", save_id=cube, frame=20, values={"POS_X": 8})
    assert c["frame"] == 20
    state = call("get_timeline", save_id=cube)
    assert state["animated"]
    keys = {k["frame"]: k for k in state["keyframes"]}
    assert len(keys) == 2 and keys[10]["values"]["POS_X"] == 5 and keys[20]["values"]["POS_X"] == 8, state
    call("add_keyframe", save_id=cube, frame=-1, error=True)
    call("add_keyframe", save_id=cube, frame=12.5, error=True)
    call("set_timeline_values", save_id=cube, frame=15, values={"NOT_A_REAL_PROPERTY": 1}, error=True)
    call("delete_keyframe", save_id=cube, frame=10)
    assert [k["frame"] for k in call("get_timeline", save_id=cube)["keyframes"]] == [20]
    call("history_action", action="undo")
    assert sorted(k["frame"] for k in call("get_timeline", save_id=cube)["keyframes"]) == [10, 20]

    snapshot = call("get_timelines", save_ids=[sibling, folder, cube], include_children=True)
    assert snapshot == {"count": 3, "timelines": [
        call("get_timeline", save_id=sid) for sid in (sibling, folder, cube)
    ]}, snapshot
    compact = call("get_timelines", save_ids=[folder, cube], include_keyframes=False)
    assert compact["count"] == 2
    for item, sid in zip(compact["timelines"], (folder, cube)):
        expected = call("get_timeline", save_id=sid)
        expected.pop("keyframes")
        expected.pop("children", None)
        assert item == expected
    call("get_timelines", save_ids=[], error=True)
    call("get_timelines", save_ids=[folder, folder], error=True)
    call("get_timelines", save_ids=["invalid-timeline"], error=True)
    call("get_timelines", save_ids=[folder], include_keyframes="false", error=True)

    mirror_a = create("surface", prefix + "-mirror-a")
    mirror_b = create("surface", prefix + "-mirror-b")
    call("select_timelines", save_ids=[folder, sibling])
    mirror_selection = call("get_app_state")["selected_save_ids"]

    def assert_mirrors(a, b):
        first = call("get_timeline", save_id=mirror_a)
        second = call("get_timeline", save_id=mirror_b)
        assert (first["planar_mirror"], second["planar_mirror"]) == (a, b), (first, second)
        assert call("get_app_state")["selected_save_ids"] == mirror_selection
        return first, second

    assert_mirrors(False, False)
    call("set_planar_mirror", save_id=mirror_a, enabled=True)
    assert_mirrors(True, False)
    material = call("set_planar_mirror", save_id=mirror_a, mix=0.25, roughness=0.5, tint="#204060")
    expected_material = material["planar_mirror_settings"]
    assert abs(expected_material["mix"] - 0.25) < 1e-6
    assert abs(expected_material["roughness"] - 0.5) < 1e-6
    assert expected_material["tint"].lower() == "#204060"
    call("set_planar_mirror", save_id=mirror_b, enabled=True)
    call("set_planar_mirror", save_id=mirror_b, enabled=True)
    before_mirrors = assert_mirrors(True, True)
    before_cube = call("get_timeline", save_id=cube)
    call("set_planar_mirror", save_id=cube, enabled=True, error=True)
    call("set_planar_mirror", save_id=mirror_a, enabled="false", mix=0.75, error=True)
    assert call("get_timeline", save_id=cube) == before_cube
    assert assert_mirrors(True, True) == before_mirrors

    call("history_action", action="undo")
    first, _ = assert_mirrors(True, False)
    assert first["planar_mirror_settings"] == expected_material
    call("history_action", action="undo")
    assert_mirrors(False, False)
    call("history_action", action="redo")
    first, _ = assert_mirrors(True, False)
    assert first["planar_mirror_settings"] == expected_material
    call("history_action", action="redo")
    assert assert_mirrors(True, True) == before_mirrors
    call("history_action", action="undo")
    call("history_action", action="undo")
    assert_mirrors(False, False)
    print("planar mirror history verified")

    label = create("text", prefix + "-text", text="#abcdef")
    assert call("get_timeline", save_id=label)["text"] == "#abcdef"
    call("set_timeline_values", save_id=label, values={"TEXT": cube})
    assert call("get_timeline", save_id=label)["text"] == cube

    root_cube = create("cube", prefix + "-aim-root")
    call("add_keyframe", save_id=root_cube, frame=0, values={"POS_Y": 0, "TRANSITION": "linear"})
    call("add_keyframe", save_id=root_cube, frame=20, values={"POS_Y": 20})
    call("set_playback", marker=4, playing=False)
    before_look = call("get_app_state")
    root_before = call("get_timeline", save_id=root_cube)
    call("set_timeline_values", save_id=root_cube, frame=900, look_at=[10, 30, 10],
         values={"NOT_A_REAL_PROPERTY": 1}, error=True)
    call("add_keyframe", save_id=root_cube, frame=901, look_at=[10, 30, 10],
         values={"POS_X": "invalid"}, error=True)
    call("set_timeline_values", save_id=root_cube, frame=902, look_at=[10, 30, 10],
         values=[], error=True)
    call("add_keyframe", save_id=root_cube, frame=903, values=[], error=True)
    call("set_timeline_values", save_id=root_cube, frame=904, look_at=[10, 30, 10], text=123, error=True)
    assert call("get_app_state") == before_look
    assert call("get_timeline", save_id=root_cube) == root_before

    looked = call("set_timeline_values", save_id=root_cube, frame=10, look_at=[14, 30, 10],
                  values={"POS_X": 4})
    assert looked["frame"] == 10
    pose = next(k["values"] for k in call("get_timeline", save_id=root_cube)["keyframes"] if k["frame"] == 10)
    assert abs(pose["POS_X"] - 4) < 1e-6 and abs(pose["POS_Y"] - 10) < 1e-6, pose
    angles = {"ROT_X": -math.degrees(math.atan2(10, math.hypot(10, 20))),
              "ROT_Z": math.degrees(math.atan2(10, 20))}
    for name, angle in angles.items():
        assert abs((pose[name] - angle + 180) % 360 - 180) < 1e-5, pose

    cam = create("camera", prefix + "-camera")
    call("camera_look_at", save_id=cam, target=[0, 50, 20])
    before_aim, camera_before, _, _, _, _, after_aim, camera_after = call_batch(
        ("get_app_state", {}, False),
        ("get_timeline", {"save_id":cam}, False),
        ("camera_look_at", {"save_id":cam,"frame":999,"target_save_id":"invalid-target"}, True),
        ("camera_look_at", {"save_id":cam,"frame":998}, True),
        ("camera_look_at", {"save_id":cam,"frame":997,"target":["0",0,0]}, True),
        ("camera_look_at", {"save_id":cam,"frame":996,"target_save_id":cube,"target_offset":[0,0,None]}, True),
        ("get_app_state", {}, False),
        ("get_timeline", {"save_id":cam}, False),
    )
    assert_state_equal(before_aim, after_aim)
    assert_state_equal(camera_before, camera_after)

    offset = [1, 2, 3]
    aimed = call("camera_look_at", save_id=cam, frame=10, target_save_id=cube, target_offset=offset)
    target_pos = call("get_timeline", save_id=cube)["world_pos"]
    assert aimed["target"] == [value + delta for value, delta in zip(target_pos, offset)], aimed
    key = next(key for key in call("get_timeline", save_id=cam)["keyframes"] if key["frame"] == 10)
    for axis in ("x", "z"):
        angle = key["values"].get("ROT_" + axis.upper(), 0)
        assert abs((angle - aimed["rot_" + axis] + 180) % 360 - 180) < 1e-5, key
    call("camera_look_at", save_id=cube, target=[0, 50, 20], error=True)
    call("camera_look_at", save_id="invalid-camera", target=[0, 50, 20], error=True)
    call("list_camera_effects", camera_save_id="invalid-camera", error=True)
    call("configure_particles", save_id=cube, spawn_amount=10, error=True)
    playback = call("get_app_state")
    original_repeat = playback["timeline_repeat_mode"]
    try:
        for mode in ("off", "repeat", "SEAMLESS"):
            actual = call("set_playback", repeat=mode)
            assert actual["timeline_repeat_mode"] == mode.lower()
            assert call("get_app_state")["timeline_repeat_mode"] == mode.lower()
            resource = rpc("resources/read", {"uri": "mineimator://state"})["contents"]
            assert json.loads(resource[0]["text"])["timeline_repeat_mode"] == mode.lower()

        before = call("get_app_state")
        call("set_playback", marker=999, repeat="unknown", error=True)
        call("set_playback", tempo=120, playing="yes", error=True)
        call("set_playback", marker="10", repeat="off", error=True)
        call("set_playback", tempo=False, repeat="off", error=True)
        assert call("get_app_state") == before
    finally:
        assert call("set_playback", repeat=original_repeat)["timeline_repeat_mode"] == original_repeat
    print("playback state round-trip passed")
    print("scene regression checks passed")
finally:
    for sid in reversed(created):
        call("delete_timeline", save_id=sid)
