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



def capture(sid):
    return call("capture_pose", save_id=sid)["pose"]


def point(sid):
    return call("get_timeline", save_id=sid)["world_pos"]


def reflected(vector, axis):
    result=list(vector)
    result[axis]=-result[axis]
    return result


def near(a,b):
    assert math.dist(a,b)<1e-5, (a,b)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-pose-mirror-") as tmp:
    call("project_action",action="new",name="mirror",folder=tmp)
    source=call("create_object",type="character",name="source",
                values={"POS_X":0,"POS_Y":0,"POS_Z":0})["save_id"]
    target=call("create_object",type="character",name="target",
                values={"POS_X":0,"POS_Y":0,"POS_Z":0})["save_id"]
    invalid=call("create_object",type="controller",name="not a human")["save_id"]
    call("set_playback",marker=0,playing=False)
    original=capture(source)
    recipe=json.loads(json.dumps(original))
    for name, rotation in {"left_arm":[12,23,34],"right_arm":[-11,6,-9],
                           "left_leg":[17,-13,21],"right_leg":[-8,19,-16],
                           "body":[5,11,-7],"head":[-9,13,24]}.items():
        recipe["parts"][name]["rotation"]=rotation
    call("apply_pose",save_id=source,pose=recipe,frame=0)
    assert capture(source)==recipe

    baseline=call("get_app_state")
    source_result=call("mirror_pose",save_id=source)
    target_result=call("mirror_pose",save_id=target,pose=recipe)
    assert call("get_app_state")==baseline
    mirrored=source_result["pose"]
    axis="xyz".index(source_result["reflection_axis"])
    pairs=source_result["pairs"]
    assert axis in (0,1)
    assert pairs["left_arm"]=="right_arm" and pairs["right_leg"]=="left_leg" and pairs["head"]=="head"
    assert target_result["pose"]==mirrored and target_result["reflection_axis"]==source_result["reflection_axis"]
    assert set(pairs)==set(recipe["parts"])
    for name,opposite in pairs.items():
        expected=recipe["parts"][opposite]["rotation"]
        assert mirrored["parts"][name]["rotation"]==[v if k==axis else -v for k,v in enumerate(expected)]
        assert mirrored["parts"][name]["parent"]==recipe["parts"][name]["parent"]
    assert call("mirror_pose",save_id=target,pose=mirrored)["pose"]==recipe
    bad=json.loads(json.dumps(recipe))
    bad["parts"]["left_arm"]["parent"]="bad"
    for args in ({"save_id":target,"pose":bad},
                 {"save_id":invalid,"pose":recipe},
                 {"save_id":target,"pose":recipe,"apply":True,"frame":1.5},
                 {"save_id":target,"pose":recipe,"frame":4},
                 {"save_id":target,"pose":recipe,"apply":"true"}):
        raw("mirror_pose",args,error=True)
        assert capture(target)==original
    result=call("mirror_pose",save_id=target,pose=recipe,apply=True,frame=0)
    assert result["pose"]==mirrored and not result["applied"]["undo_grouped"]
    assert capture(target)==mirrored
    assert capture(source)==recipe

    source_parts=source_result["part_save_ids"]
    target_parts=target_result["part_save_ids"]
    markers=[]
    for name in ("left_arm","right_arm","left_leg","right_leg","head","body"):
        other=pairs[name]
        near(reflected(point(source_parts[name]),axis),point(target_parts[other]))
        for index,local in enumerate(([2,0,0],[0,3,0],[0,0,4])):
            world_marker=reflected(local,axis)
            a=call("create_object",type="controller",name=f"source {name} axis {index}",
                   parent_save_id=source_parts[name], values={"POS_X":local[0],"POS_Y":local[1],"POS_Z":local[2]})["save_id"]
            b=call("create_object",type="controller",name=f"target {other} axis {index}",
                   parent_save_id=target_parts[other],values={"POS_X":world_marker[0],"POS_Y":world_marker[1],
                                                            "POS_Z":world_marker[2]})["save_id"]
            markers.append((a,b))
            near(reflected(point(a),axis),point(b))

    stored=call("pose_library",action="capture",save_id=source,name="Asymmetric")
    flipped=call("pose_library",action="mirror_clone",pose_id=stored["id"],save_id=target,name="Mirrored")
    assert flipped["id"]!=stored["id"] and flipped["pose"]==mirrored
    assert call("history_action",action="undo")["ok"]
    assert [p["id"] for p in call("pose_library",action="list")["poses"]]==[stored["id"]]
    assert call("history_action",action="redo")["ok"]
    assert call("pose_library",action="get",pose_id=flipped["id"])["pose"]==mirrored
    saved=call("project_action",action="save")
    assert saved["saved"] and call("project_action",action="open",path=saved["path"])["loaded"]
    call("set_playback",marker=0,playing=False)
    assert capture(source)==recipe and capture(target)==mirrored
    assert call("pose_library",action="get",pose_id=flipped["id"])["pose"]==mirrored
    for a,b in markers:
        near(reflected(point(a),axis),point(b))

print("native human rotation mirror: rest geometry validation, involution, reflected native child basis transforms, catalog undo/redo and save/reopen passed")
