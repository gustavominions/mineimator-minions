import argparse
import base64
import hashlib
import struct
import math
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--bend-output", type=Path)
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

with tempfile.TemporaryDirectory(prefix="minions-bend-ik-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="bend-ik oracle", folder=str(root))
    previous = timelines()
    character = call("create_object", type="character", name="bend character")["save_id"]
    parts = [sid for sid in timelines() if sid not in previous and sid != character]
    supported = [sid for sid in parts if call("configure_ik", save_id=sid)["bend_ik_supported"]]
    limbs = [sid for sid in supported if "arm" in timelines()[sid]["name"].lower()]
    assert limbs, ("default human must have a Bend-IK arm", supported)
    limb = limbs[0]
    markers = [
        call("create_object", type="cube", name="bend probe a", parent_save_id=limb,
             values={"POS_Z":-10,"SCA_X":.18,"SCA_Y":.18,"SCA_Z":.18,"RGB_MUL":"#EE7030"})["save_id"],
        call("create_object", type="cube", name="bend probe b", parent_save_id=limb,
             values={"POS_Y":6,"POS_Z":-10,"SCA_X":.18,"SCA_Y":.18,"SCA_Z":.18,"RGB_MUL":"#30A0EE"})["save_id"]
    ]
    target = call("create_object", type="controller", name="bend orientation", values={"POS_X":40})["save_id"]
    unrelated = call("create_object", type="controller", name="unrelated",
                     values={"POS_X":80,"POS_Y":20})["save_id"]
    camera = call("create_object", type="camera", name="bend camera",
                  values={"POS_X":0,"POS_Y":-125,"POS_Z":20,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
    call("set_playback", marker=0, playing=False)
    unrelated_before = pos(unrelated)

    def snapshot(label):
        call("set_playback", marker=0, playing=False)
        positions = [pos(sid) for sid in markers]
        result = raw("render_camera_frame", {"camera_save_id":camera,"renderer":"standard",
                                              "frame":0,"width":192,"height":128,"samples":1})
        png = base64.b64decode(result["content"][1]["data"],validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II",png[16:24]) == (192,128)
        if opts.bend_output:
            opts.bend_output.mkdir(parents=True, exist_ok=True)
            (opts.bend_output/(label+".png")).write_bytes(png)
        assert pos(unrelated) == unrelated_before
        return positions,png

    def displacement(a,b):
        return max(math.dist(x,y) for x,y in zip(a[0],b[0]))

    before = snapshot("before")
    manual = {}
    for angle in (-45,22.5,45):
        call("set_timeline_values", save_id=limb, frame=0, values={"BEND_ANGLE_X":angle})
        manual[angle] = snapshot("manual-"+str(angle))
    assert any(displacement(before,m)>1 and before[1]!=m[1] for m in manual.values()), (
        "authored limb bend must affect native attached markers and render",before[0],{k:v[0] for k,v in manual.items()})
    call("set_timeline_values", save_id=limb, frame=0, values={"BEND_ANGLE_X":0})
    restored = snapshot("restored")
    assert displacement(before,restored)<1e-5 and before[1]==restored[1]
    edit = call("configure_ik", save_id=limb, frame=0, bend_ik_target_save_id=target,bend_ik_influence=0)
    modifier = edit["bend_ik_modifier_save_id"]
    assert modifier and edit["bend_ik_supported"]
    call("set_timeline_values", save_id=target, frame=0, values={"ROT_X":-45})
    zero = snapshot("zero")
    assert displacement(before,zero)<1e-5 and before[1]==zero[1]
    call("set_timeline_values", save_id=limb, frame=0, values={"BEND_ANGLE_X":45})
    zero_authored = snapshot("zero-authored")
    assert displacement(manual[45],zero_authored)<1e-5 and manual[45][1]==zero_authored[1]
    call("set_timeline_values", save_id=limb, frame=0, values={"BEND_ANGLE_X":0})
    zero_restored = snapshot("zero-restored")
    assert displacement(before,zero_restored)<1e-5 and before[1]==zero_restored[1]
    edit = call("configure_ik", save_id=limb, frame=0, bend_ik_influence=1)
    assert edit["bend_ik_modifier_save_id"] == modifier
    active = {-45:snapshot("active--45")}
    call("set_timeline_values", save_id=target, frame=0, values={"ROT_X":45})
    active[45] = snapshot("active-45")
    actual = call("configure_ik", save_id=limb)
    assert actual["bend_ik_target_save_id"]==target and actual["bend_ik_influence"]==1
    assert call("get_timeline", save_id=limb)["values"].get("BEND_ANGLE_X",0)==0
    moving = [angle for angle,p in active.items() if displacement(zero,p)>1 and zero[1]!=p[1]]
    assert len(moving)==1, ("one native arm bend direction must clamp",[(k,v[0]) for k,v in active.items()])
    direction = moving[0]
    assert displacement(active[direction],manual[45])<1e-5
    assert displacement(active[-direction],manual[-45])<1e-5
    call("set_timeline_values", save_id=target, frame=0, values={"ROT_X":direction})
    call("configure_ik", save_id=limb, frame=0, bend_ik_influence=.5)
    half = snapshot("half")
    assert displacement(half,manual[22.5])<1e-5 and half[1]!=zero[1]

    def same(a,b):
        return displacement(a,b)<1e-5 and a[1]==b[1]

    def authored(angle, influence):
        state=call("configure_ik",save_id=limb)
        assert state["bend_ik_modifier_save_id"]==modifier and state["bend_ik_target_save_id"]==target
        assert state["bend_ik_influence"]==influence
        assert call("get_timeline",save_id=limb)["values"].get("BEND_ANGLE_X",0)==angle

    call("configure_ik",save_id=limb,frame=0,bend_ik_influence=0)
    call("set_timeline_values",save_id=limb,frame=0,values={"BEND_ANGLE_X":45})
    same_zero=snapshot("same-authored-zero")
    authored(45,0)
    assert same(same_zero,manual[45])
    same_pose={}
    for amount in (.01,.5,1):
        edit=call("configure_ik",save_id=limb,frame=0,bend_ik_influence=amount)
        assert edit["bend_ik_modifier_save_id"]==modifier
        authored(45,amount)
        same_pose[amount]=snapshot("same-authored-"+str(amount))
    assert same(same_pose[1],same_zero), ("native matching bend full endpoint",same_zero[0],same_pose[1][0])

    call("configure_ik",save_id=limb,frame=0,bend_ik_influence=0)
    call("set_timeline_values",save_id=limb,frame=0,values={"BEND_ANGLE_X":33.75})
    mixed_expected=snapshot("mixed-expected")
    authored(33.75,0)
    call("set_timeline_values",save_id=limb,frame=0,values={"BEND_ANGLE_X":22.5})
    mixed_zero=snapshot("mixed-zero")
    authored(22.5,0)
    assert same(mixed_zero,manual[22.5])
    assert displacement(mixed_expected,mixed_zero)>.1 and mixed_expected[1]!=mixed_zero[1]
    call("configure_ik",save_id=limb,frame=0,bend_ik_influence=.5)
    mixed=snapshot("mixed-half")
    authored(22.5,.5)
    call("history_action",action="undo")
    authored(22.5,0)
    assert same(snapshot("mixed-undo"),mixed_zero), "native mixed influence undo changed endpoint"
    call("history_action",action="redo")
    authored(22.5,.5)
    assert same(snapshot("mixed-redo"),mixed), "native mixed influence redo changed result"
    mixed_path=Path(call("project_action",action="save")["path"])
    mixed_bytes=mixed_path.read_bytes()
    def parse_project(data):
        def unique(pairs):
            result={}
            for key,value in pairs:
                assert key not in result, ("duplicate native JSON key",key)
                result[key]=value
            return result
        return json.loads(data,object_pairs_hook=unique)
    if opts.bend_output:
        (opts.bend_output/"mixed-before-save.json").write_bytes(mixed_bytes)
    mixed_data=parse_project(mixed_bytes)
    limb_key=next(t for t in mixed_data["timelines"] if t["id"]==limb)["keyframes"]["0"]
    mod_key=next(t for t in mixed_data["timelines"] if t["id"]==modifier)["keyframes"]["0"]
    assert limb_key["BEND_ANGLE_X"]==22.5 and mod_key["BEND_IK_TARGET"]==target and mod_key["BEND_IK_INFLUENCE"]==.5
    assert call("project_action",action="open",path=str(mixed_path))["loaded"]
    authored(22.5,.5)
    mixed_reopen=snapshot("mixed-reopened")
    assert same(mixed_reopen,mixed), "native mixed bend save/reopen changed result"
    reopened_path=Path(call("project_action",action="save")["path"])
    reopened_bytes=reopened_path.read_bytes()
    if opts.bend_output:
        (opts.bend_output/"mixed-after-reopen.json").write_bytes(reopened_bytes)
    reopened_data=parse_project(reopened_bytes)
    assert call("project_action",action="open",path=str(reopened_path))["loaded"]
    authored(22.5,.5)
    canonical_pose=snapshot("mixed-canonical-reopened")
    assert same(canonical_pose,mixed), "native second reopen changed result"
    canonical_bytes=Path(call("project_action",action="save")["path"]).read_bytes()
    if opts.bend_output:
        (opts.bend_output/"mixed-canonical-save.json").write_bytes(canonical_bytes)
    canonical_data=parse_project(canonical_bytes)

    def differences(a,b,path=()):
        if isinstance(a,dict) and isinstance(b,dict):
            for key in sorted(a.keys()|b.keys()):
                if key not in a or key not in b:
                    yield [*path,key],a.get(key,"<missing>"),b.get(key,"<missing>")
                else:
                    yield from differences(a[key],b[key],(*path,key))
        elif isinstance(a,list) and isinstance(b,list):
            if len(a)!=len(b):
                yield [*path,"length"],len(a),len(b)
            for index,(x,y) in enumerate(zip(a,b)):
                yield from differences(x,y,(*path,index))
        elif a!=b:
            yield list(path),a,b

    persistence={
        "full_parsed_first":mixed_data==reopened_data,
        "full_parsed_second":reopened_data==canonical_data,
        "first_raw_exact":mixed_bytes==reopened_bytes,
        "second_canonical_raw_exact":reopened_bytes==canonical_bytes,
        "first_sha":hashlib.sha256(mixed_bytes).hexdigest(),
        "reopened_sha":hashlib.sha256(reopened_bytes).hexdigest(),
        "canonical_sha":hashlib.sha256(canonical_bytes).hexdigest(),
        "first_differences":list(differences(mixed_data,reopened_data)),
        "second_differences":list(differences(reopened_data,canonical_data)),
    }
    print("native Bend-IK full persistence",json.dumps(persistence),flush=True)
    if opts.bend_output:
        (opts.bend_output/"mixed-persistence.json").write_text(json.dumps(persistence,indent=2),encoding="utf-8")
    continuity = {
        "near_zero_same":same(same_pose[.01],same_zero),
        "half_same":same(same_pose[.5],same_zero),
        "full_same":same(same_pose[1],same_zero),
        "mixed_half":same(mixed,mixed_expected),
        "near_zero_drift":displacement(same_pose[.01],same_zero),
        "half_drift":displacement(same_pose[.5],same_zero),
        "mixed_drift":displacement(mixed,mixed_expected),
        "same_zero_sha":hashlib.sha256(same_zero[1]).hexdigest(),
        "near_zero_sha":hashlib.sha256(same_pose[.01][1]).hexdigest(),
        "half_sha":hashlib.sha256(same_pose[.5][1]).hexdigest(),
        "full_sha":hashlib.sha256(same_pose[1][1]).hexdigest(),
        "mixed_expected_sha":hashlib.sha256(mixed_expected[1]).hexdigest(),
        "mixed_actual_sha":hashlib.sha256(mixed[1]).hexdigest(),
        "history_and_reopen":True,
        "authored_and_modifier_exact":True,
    }
    print("native Bend-IK authored continuity",json.dumps(continuity),flush=True)
    if opts.bend_output:
        (opts.bend_output/"continuity.json").write_text(json.dumps(continuity,indent=2),encoding="utf-8")
    call("set_timeline_values",save_id=limb,frame=0,values={"BEND_ANGLE_X":0})
    call("configure_ik", save_id=limb, frame=0, bend_ik_influence=1)
    full = snapshot("full")
    assert displacement(full,active[direction])<1e-5 and full[1]==active[direction][1]
    path = Path(call("project_action", action="save")["path"])
    data = json.loads(path.read_bytes())
    key = next(t for t in data["timelines"] if t["id"]==modifier)["keyframes"]["0"]
    assert key["BEND_IK_TARGET"]==target and key.get("BEND_IK_INFLUENCE",1)==1
    assert call("project_action", action="open", path=str(path))["loaded"]
    reopened = snapshot("reopened")
    actual = call("configure_ik", save_id=limb)
    assert actual["bend_ik_target_save_id"]==target and actual["bend_ik_influence"]==1
    assert displacement(full,reopened)<1e-5 and full[1]==reopened[1]
    records = [("before",before),("manual--45",manual[-45]),("manual-22.5",manual[22.5]),("manual-45",manual[45]),
               ("zero",zero),("zero-authored",zero_authored),("zero-restored",zero_restored),
               ("active--45",active[-45]),("active-45",active[45]),("half",half),("full",full),("reopened",reopened)]
    review = {label:{"positions":value[0],"distance_from_before":displacement(before,value),
                     "png_sha256":hashlib.sha256(value[1]).hexdigest()} for label,value in records}
    print("native Bend-IK orientation response",json.dumps(review),flush=True)
    if opts.bend_output:
        (opts.bend_output/"review.json").write_text(json.dumps(review,indent=2),encoding="utf-8")
    assert any(displacement(zero,p)>1 and zero[1]!=p[1] for p in active.values()), review
    assert displacement(active[-45],active[45])>1 and active[-45][1]!=active[45][1], review
    print("native Bend-IK target orientation moves attached markers and render, with persisted influence",flush=True)
    assert persistence["full_parsed_first"] and persistence["full_parsed_second"] and persistence["second_canonical_raw_exact"], (
        "native bend project persistence differs beyond initial canonicalization",persistence)
    assert continuity["near_zero_same"] and continuity["half_same"] and continuity["full_same"] and continuity["mixed_half"], (
        "Bend-IK influence must interpolate the authored signed bend to its target without a discontinuity",continuity)
    print("native Bend-IK blended authored bend continuity exact",flush=True)

