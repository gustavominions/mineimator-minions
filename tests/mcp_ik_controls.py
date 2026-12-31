import argparse
import math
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



def timelines():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def pos(sid):
    return call("get_timeline", save_id=sid)["world_pos"]


def add(a,b):
    return [x+y for x,y in zip(a,b)]


def sub(a,b):
    return [x-y for x,y in zip(a,b)]


def dot(a,b):
    return sum(x*y for x,y in zip(a,b))


def radial(point, origin, end):
    limb = sub(end, origin)
    p = sub(point, origin)
    factor = dot(p, limb) / dot(limb, limb)
    return [x-factor*y for x,y in zip(p,limb)]


def solved(limb, target, pole, frame):
    call("set_playback", marker=frame, playing=False)
    state = call("configure_ik", save_id=limb)
    assert state["ik_target_save_id"] == target and state["ik_pole_save_id"] == pole, state
    joints = state["ik_solved_joints_world"]
    assert len(joints) == 3 and all(len(p) == 3 for p in joints), state
    origin, middle, endpoint = joints
    assert math.dist(endpoint, pos(target)) < .25, (joints, pos(target), state)
    assert dot(radial(middle,origin,endpoint), radial(pos(pole),origin,endpoint)) > 0, (joints,pos(pole))
    return joints


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-ik-") as tmp:
    directory = Path(tmp)
    call("project_action", action="new", name="ik", folder=str(directory / "scene"))
    rig = call("create_object", type="folder", name="rig")["save_id"]
    previous = timelines()
    character = call("create_object", type="character", name="character", parent_save_id=rig)["save_id"]
    parts = [sid for sid in timelines() if sid not in previous and sid != character]
    capabilities = {sid: call("configure_ik", save_id=sid) for sid in parts}
    limb = next(sid for sid, cap in capabilities.items() if cap["ik_supported"])
    call("set_playback", marker=0, playing=False)
    origin = pos(limb)
    endpoint = add(origin, [2,3,-6])
    pole_a = add(origin, [8,-5,-2])
    pole_b = add(origin, [-8,5,-2])
    child = call("create_object", type="folder", name="invalid descendant", parent_save_id=limb)["save_id"]
    before = timelines()
    for invalid in (
        {"ik_target_position":[1,2], "ik_pole_position":pole_a},
        {"ik_target_position":endpoint, "ik_pole_name":12, "ik_pole_position":pole_a},
        {"ik_target_position":endpoint, "ik_target_save_id":rig},
        {"ik_target_position":endpoint, "controller_parent_save_id":child},
        {"ik_target_save_id":child, "ik_pole_position":pole_a},
        {"ik_pole_position":pole_a, "ik_blend":2},
    ):
        raw("configure_ik", {"save_id":limb, **invalid}, error=True)
        assert timelines() == before
    result = call("configure_ik", save_id=limb, frame=0, ik_target_position=endpoint,
                  ik_pole_position=pole_a, controller_parent_save_id=rig,
                  ik_target_name="hand target", ik_pole_name="elbow pole", ik_blend=1, ik_angle_offset=0)
    controllers = {control["role"]: control["save_id"] for control in result["created_controllers"]}
    target,pole = controllers["target"],controllers["pole"]
    modifier = result["ik_modifier_save_id"]
    assert target != pole and modifier
    state = timelines()
    assert state[target]["parent_save_id"] == state[pole]["parent_save_id"] == rig
    assert pos(target) == endpoint and pos(pole) == pole_a
    a = solved(limb,target,pole,0)
    call("set_timeline_values", save_id=pole, frame=20,
         values={"POS_X":pole_b[0],"POS_Y":pole_b[1],"POS_Z":pole_b[2]})
    b = solved(limb,target,pole,20)
    assert math.dist(a[2], b[2]) < .25 and math.dist(a[1], b[1]) > 1, (a,b)
    assert math.dist(a[0], b[0]) < .0001, (a,b)
    reused = call("configure_ik",save_id=limb,frame=0,ik_pole_save_id=pole)
    assert reused["ik_modifier_save_id"] == modifier and reused["created_controllers"] == []
    saved = call("project_action",action="save")
    path = Path(saved["path"])
    document = json.loads(path.read_bytes())
    record = next(t for t in document["timelines"] if t["id"] == modifier)
    assert record["keyframes"]["0"]["IK_TARGET"] == target
    assert record["keyframes"]["0"]["IK_TARGET_ANGLE"] == pole
    outfile = directory / "ik.miobject"
    assert call("export_rig",save_id=rig,output_path=str(outfile))["saved"]
    assert call("project_action",action="open",path=str(path))["loaded"]
    for frame, expected in ((0,a),(20,b)):
        actual = solved(limb,target,pole,frame)
        assert max(math.dist(p,q) for p,q in zip(expected,actual)) < .0001, (expected,actual)

    imported = call("import_asset_to_scene",path=str(outfile))["created_timelines"]
    names = {t["name"]:t["save_id"] for t in imported}
    new_target,new_pole = names["hand target"],names["elbow pole"]
    assert target != new_target and pole != new_pole
    call("set_playback",marker=0,playing=False)
    imported_modifier = next(t for t in imported if t.get("parent_save_id") and
        call("get_timeline",save_id=t["save_id"])["values"].get("IK_TARGET") == new_target and
        call("get_timeline",save_id=t["save_id"])["values"].get("IK_TARGET_ANGLE") == new_pole and
        call("get_timeline",save_id=t["save_id"])["type_id"] == timelines()[modifier]["type_id"])
    imported_limb = imported_modifier["parent_save_id"]
    new_a = solved(imported_limb,new_target,new_pole,0)
    new_b = solved(imported_limb,new_target,new_pole,20)
    assert math.dist(new_a[2],new_b[2]) < .25 and math.dist(new_a[1],new_b[1]) > 1, (new_a,new_b)

print("native IK guide controllers: actual solved joint response, target/pole refs, rejection, reuse, reusable rig import and save/reopen passed")
