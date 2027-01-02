import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

parser=argparse.ArgumentParser(description="native IK zero influence preserves authored limb")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid=0


def call(name,/,*,raw=False,**args):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}}).encode()
    request=urllib.request.Request(url,data,headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(request,timeout=120) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def near(a,b,tol=1e-5):
    return len(a)==len(b) and all(abs(x-y)<=tol for x,y in zip(a,b))


def same_basis(a,b):
    return all(near(x,y) for x,y in zip(a,b))


def delta(a,b):
    return max(abs(x-y) for u,v in zip(a,b) for x,y in zip(u,v))


def dot(a,b):
    return sum(x*y for x,y in zip(a,b))


def read(sid):
    return call("get_timeline",save_id=sid)


def basis(owner,markers):
    origin=read(owner)["world_pos"]
    return [[p-o for p,o in zip(read(sid)["world_pos"],origin)] for sid in markers]




assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="ik-zero-blend",folder=str(root/"scene"))
character=call("create_object",type="character",name="character")["save_id"]
rows=call("list_timelines")["timelines"]
limb=next(row["save_id"] for row in rows if "arm" in row["name"].lower() and
          call("configure_ik",save_id=row["save_id"])["ik_supported"])
angles={"ROT_X":15,"ROT_Z":20,"BEND_ANGLE_X":22.5}
call("set_timeline_values",save_id=limb,frame=0,values=angles)
markers=[]
for index,(values,color) in enumerate((({"POS_Z":-10},"#EE7030"),({"POS_Y":6,"POS_Z":-10},"#30A0EE"),
                                      ({"POS_X":5,"POS_Z":-8},"#60C040"))):
    markers.append(call("create_object",type="cube",name="limb marker "+str(index),parent_save_id=limb,
        values=dict(values,SCA_X=.18,SCA_Y=.18,SCA_Z=.18,RGB_MUL=color))["save_id"])
camera=call("create_object",type="camera",name="camera",
    values={"POS_X":0,"POS_Y":-125,"POS_Z":20,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
call("set_environment",ground_show=False,sky_clouds_show=False,wind=False)
call("set_playback",marker=0,playing=False)
origin=read(limb)["world_pos"]
endpoint=[x+y for x,y in zip(origin,[2,3,-6])]
polepos=[x+y for x,y in zip(origin,[8,-5,-2])]
def control(name,point):
    return call("create_object",type="controller",name=name,
        values=dict(zip(("POS_X","POS_Y","POS_Z"),point)))["save_id"]
target=control("hand target",endpoint)
pole=control("elbow pole",polepos)
call("select_timelines",save_ids=[camera])
project=Path(call("project_action",action="save")["path"])
ids=[character,limb,*markers,camera,target,pole]
modes=("standard","realistic")

def sample(name,frame=0):
    call("set_playback",marker=frame,playing=False)
    call("select_timelines",save_ids=[camera])
    state=call("get_app_state")
    source=project.read_bytes()
    rows={sid:read(sid) for sid in ids}
    native=call("configure_ik",save_id=limb)
    positions=[rows[sid]["world_pos"] for sid in [limb,*markers]]
    images={}
    for mode in modes:
        def render():
            result=call("render_camera_frame",raw=True,camera_save_id=camera,
                renderer=mode,frame=frame,width=192,height=128,samples=2 if mode=="realistic" else 1)
            image=base64.b64decode(result["content"][1]["data"],validate=True)
            assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II",image[16:24])==(192,128)
            return image
        image=render()
        assert render()==image
        (root/f"{name}-{mode}.png").write_bytes(image)
        images[mode]=image
    assert call("get_app_state")==state and {sid:read(sid) for sid in ids}==rows
    assert call("configure_ik",save_id=limb)==native and project.read_bytes()==source
    authored=next(k["values"] for k in rows[limb]["keyframes"] if k["frame"]==0)
    assert all(authored.get(k)==v and rows[limb]["values"].get(k)==v for k,v in angles.items()),rows[limb]
    print("native IK zero influence sample",name,json.dumps({
        "frame":frame,"positions":positions,"blend":native["ik_blend"],"target":native["ik_target_save_id"],
        "pole":native["ik_pole_save_id"],"joints":native["ik_solved_joints_world"],"authored":angles,
        "png":{k:hashlib.sha256(v).hexdigest() for k,v in images.items()}},sort_keys=True),flush=True)
    return positions,images,native

def same(a,b):
    return a[0]==b[0] and a[1]==b[1]

def displacement(a,b):
    return max(math.dist(p,q) for p,q in zip(a[0],b[0]))

before=sample("reference")
assert before[2]["ik_target_save_id"] is None and before[2]["ik_solved_joints_world"]==[]
row=call("configure_ik",save_id=limb,frame=0,ik_target_save_id=target,ik_pole_save_id=pole,ik_blend=0,ik_angle_offset=0)
modifier=row["ik_modifier_save_id"]
assert modifier
ids.append(modifier)
zero=sample("zero")
assert zero[2]["ik_blend"]==0 and zero[2]["ik_target_save_id"]==target and zero[2]["ik_pole_save_id"]==pole

def blend(amount,frame=0):
    call("set_timeline_values",save_id=modifier,frame=frame,values={"IK_BLEND":amount,"TRANSITION":"linear"})

blend(1)
full=sample("full")
assert full[2]["ik_blend"]==1 and full[2]["ik_target_save_id"]==target
joints=full[2]["ik_solved_joints_world"]
assert len(joints)==3 and math.dist(joints[2],read(target)["world_pos"])<.25,joints
assert displacement(full,before)>1 and all(full[1][k]!=before[1][k] for k in modes)
assert call("history_action",action="undo")["ok"]
undone=sample("undo")
assert same(undone,zero) and undone[2]["ik_blend"]==0
assert call("history_action",action="redo")["ok"]
redone=sample("redo")
assert same(redone,full) and redone[2]["ik_blend"]==1
blend(0,10)
blend(1,20)
animated_full=sample("animated-full",0)
animated_zero=sample("animated-zero",10)
animated_end=sample("animated-end",20)
assert same(animated_full,full) and same(animated_end,full)
assert animated_zero[2]["ik_blend"]==0
project=Path(call("project_action",action="save")["path"])
persisted=json.loads(project.read_bytes())
keys=next(row for row in persisted["timelines"] if row["id"]==modifier)["keyframes"]
assert [keys[str(i)].get("IK_BLEND",1) for i in (0,10,20)]==[1,0,1]
assert keys["0"]["IK_TARGET"]==target and keys["0"]["IK_TARGET_ANGLE"]==pole
assert call("project_action",action="open",path=str(project))["loaded"]
reopened_zero=sample("reopened-zero",10)
reopened_full=sample("reopened-full",20)
assert same(reopened_zero,animated_zero) and same(reopened_full,full)

results=[]
for name,row in (("zero",zero),("animated-zero",animated_zero),("reopened-zero",reopened_zero)):
    results.append({"name":name,"exact_pose":row[0]==before[0],"delta":displacement(row,before),"joints_empty":row[2]["ik_solved_joints_world"]==[],
        "exact_png":{k:row[1][k]==before[1][k] for k in modes}})
print("native IK zero influence controls",json.dumps(results,sort_keys=True),flush=True)
assert all(row["exact_pose"] and row["joints_empty"] and all(row["exact_png"].values()) for row in results),"zero IK influence changed native authored pose or render"
print("native zero IK blend preserves authored rotations, bend, animated transitions, render and history",flush=True)
