import argparse
import base64
import hashlib
import struct
import math
import json
from pathlib import Path
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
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

root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
call("project_action",action="new",name="copy bend motion",folder=str(root/"project"))
call("set_playback",tempo=24,marker=0,playing=False)

def pose(frame):
    call("set_playback",marker=frame,playing=False)

def key(sid,frame,values):
    call("set_timeline_values",save_id=sid,frame=frame,values=values|{"TRANSITION":"linear"})

def rig(name,x):
    actor=call("create_object",type="character",name=name,values={"POS_X":x})["save_id"]
    native=call("capture_pose",save_id=actor)["pose"]
    parts=call("mirror_pose",save_id=actor,pose=native,apply=False)["part_save_ids"]
    limb=parts["left_arm"]
    assert call("configure_ik",save_id=limb)["bend_ik_supported"]
    probes=[]
    for label,y,color in (("a",0,"#EE7030"),("b",6,"#30A0EE")):
        probes.append(call("create_object",type="cube",name=name+" probe "+label,parent_save_id=limb,
                           values={"POS_Y":y,"POS_Z":-10,"SCA_X":.18,"SCA_Y":.18,"SCA_Z":.18,"RGB_MUL":color})["save_id"])
    return actor,limb,probes

source,src,src_probes=rig("source",-20)
follower,dst,dst_probes=rig("follower",20)
target=call("create_object",type="controller",name="bend target",values={"POS_X":70})["save_id"]
camera=call("create_object",type="camera",name="copy bend camera",
            values={"POS_Y":-125,"POS_Z":20,"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,frame=0,pos=[0,-90,24],target=[0,0,16])
camera_key=next(k for k in call("get_timeline",save_id=camera)["keyframes"] if k["frame"]==0)
angles={k:float(f"{v:.5f}") for k,v in camera_key["values"].items() if k in ("ROT_X","ROT_Y","ROT_Z")}
if angles:
    key(camera,0,angles)


def probes(actor,points):
    origin=pos(actor)
    return [sub(pos(sid),origin) for sid in points]

def distance(a,b):
    return max(math.dist(x,y) for x,y in zip(a,b))

def native_frame(frame,label):
    pose(frame)
    before=call("get_app_state")
    points=[source,follower]+src_probes+dst_probes
    framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=points,width=384,height=216)
    assert [row["save_id"] for row in framing["targets"]]==points
    assert all(row["status"]=="in_frame" and row["safe90"] for row in framing["targets"]),framing
    assert call("get_app_state")==before
    result=raw("render_camera_frame",{"camera_save_id":camera,"renderer":"standard","frame":frame,
                                    "width":384,"height":216,"samples":1})
    meta=json.loads(result["content"][0]["text"])
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert meta["camera_save_id"]==camera and meta["frame"]==frame and struct.unpack(">II",png[16:24])==(384,216)
    assert call("get_app_state")==before
    (root/(label+".png")).write_bytes(png)
    return {"source":probes(source,src_probes),"follower":probes(follower,dst_probes)},png

manual={}
for angle in (0,22.5,45):
    key(src,0,{"BEND_ANGLE_X":angle})
    key(dst,0,{"BEND_ANGLE_X":angle})
    pose(0)
    manual[angle]=probes(source,src_probes)
    assert distance(manual[angle],probes(follower,dst_probes))<1e-5
assert distance(manual[0],manual[45])>1 and distance(manual[0],manual[22.5])>.1
key(src,0,{"BEND_ANGLE_X":0})
key(dst,0,{"BEND_ANGLE_X":0})
ik=call("configure_ik",save_id=src,frame=0,bend_ik_target_save_id=target,bend_ik_influence=1)
assert ik["bend_ik_supported"] and ik["bend_ik_modifier_save_id"]
directions=[]
for angle in (-45,45):
    key(target,0,{"ROT_X":angle})
    pose(0)
    if distance(probes(source,src_probes),manual[45])<1e-5:
        directions.append(angle)
assert len(directions)==1,directions
direction=directions[0]

frames=(0,5,10,20)
expected={0:0,5:45,10:22.5,20:45}
for f in frames:
    key(src,f,{"BEND_ANGLE_X":45 if f==5 else 0})
    key(target,f,{"ROT_X":direction if f>=10 else 0})
    call("configure_ik",save_id=src,frame=f,bend_ik_influence={0:0,5:0,10:.5,20:1}[f])
    key(dst,f,{"BEND_ANGLE_X":expected[f]})
manual_rows={}
manual_images={}
for f in frames:
    row,png=native_frame(f,f"manual-{f:02}")
    assert distance(row["source"],manual[expected[f]])<1e-5 and distance(row["source"],row["follower"])<1e-5,(f,row)
    manual_rows[f]=row
    manual_images[f]=png
assert manual_images[0]!=manual_images[5] and manual_images[0]!=manual_images[10], "direct bend not visible in camera"

for f in frames:
    key(dst,f,{"BEND_ANGLE_X":0})
mod=call("add_modifier",save_id=dst,modifier="copy_bend")
assert mod["ok"] and mod["modifier_save_id"]
copy=mod["modifier_save_id"]
pose(0)
key(copy,0,{"COPY_BEND_X":False,"COPY_BEND_BLEND":.25})
nondefault=call("get_timeline",save_id=copy)["values"]
assert nondefault["COPY_BEND_X"]==False and nondefault["COPY_BEND_BLEND"]==.25,nondefault
for f in frames:
    key(copy,f,{"COPY_BEND_TARGET":src,"COPY_BEND_X":True,"COPY_BEND_Y":False,"COPY_BEND_Z":False,"COPY_BEND_BLEND":1})
call("select_timelines",save_ids=[source])
copied={}
images={}
for f in frames:
    row,png=native_frame(f,f"copy-{f:02}")
    assert distance(row["source"],manual_rows[f]["source"])<1e-5
    values=call("get_timeline",save_id=copy)["values"]
    assert values["COPY_BEND_TARGET"]==src and values.get("COPY_BEND_X",True) and values.get("COPY_BEND_BLEND",1)==1,values
    assert not values.get("COPY_BEND_Y",False) and not values.get("COPY_BEND_Z",False),values
    assert call("get_timeline",save_id=dst)["values"].get("BEND_ANGLE_X",0)==0
    copied[f]=row
    images[f]=png
assert distance(copied[0]["follower"],manual[0])<1e-5 and distance(copied[5]["follower"],manual[45])<1e-5
assert images[0]==manual_images[0] and images[5]==manual_images[5]
for f in reversed(frames):
    row,png=native_frame(f,f"copy-reverse-{f:02}")
    assert row==copied[f] and png==images[f]
pose(5)
key(copy,5,{"COPY_BEND_BLEND":0})
zero,zero_png=native_frame(5,"copy-zero")
zero_values=call("get_timeline",save_id=copy)["values"]
assert zero_values["COPY_BEND_BLEND"]==0,zero_values
print("native Copy Bend zero control "+json.dumps({"source_error":distance(zero["source"],manual[45]),
    "follower_error":distance(zero["follower"],manual[0]),"rgb_changed":zero_png!=images[5],"values":zero_values}),flush=True)
assert distance(zero["source"],manual[45])<1e-5 and distance(zero["follower"],manual[0])<1e-5 and zero_png!=images[5],zero
call("history_action",action="undo")
undo,undo_png=native_frame(5,"copy-undo")
assert undo==copied[5] and undo_png==images[5]
call("history_action",action="redo")
redo,redo_png=native_frame(5,"copy-redo")
assert redo==zero and redo_png==zero_png
call("history_action",action="undo")
saved=call("project_action",action="save")
assert saved["saved"]
project=Path(saved["path"])
source_bytes=project.read_bytes()
assert call("project_action",action="open",path=str(project))["loaded"]
for f in frames:
    row,png=native_frame(f,f"copy-reopened-{f:02}")
    assert row==copied[f] and png==images[f]
assert project.read_bytes()==source_bytes
report={"frames":[{"frame":f,"expected_bend":expected[f],"source":copied[f]["source"],
                  "manual_follower":manual_rows[f]["follower"],"observed_follower":copied[f]["follower"],
                  "manual_follower_error":distance(copied[f]["follower"],manual_rows[f]["follower"]),
                  "matches_manual_rgb":images[f]==manual_images[f]} for f in frames],
        "scope":"native attached marker trajectories and rendered frames, not eye or contact inference"}
(root/"copy-bend-review.json").write_text(json.dumps(report,indent=2)+"\n")
print("native Copy Bend source evaluated versus authored baseline "+json.dumps(report),flush=True)
assert all(row["manual_follower_error"]<1e-5 and row["matches_manual_rgb"] for row in report["frames"]),report
print("native Copy Bend follows evaluated source deformation with exact manual controls and reopen",flush=True)
