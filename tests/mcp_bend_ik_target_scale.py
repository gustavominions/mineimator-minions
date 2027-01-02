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

parser=argparse.ArgumentParser(description="native Bend-IK ignores target scale")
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
call("project_action",action="new",name="bend-ik-target-scale",folder=str(root/"scene"))
character=call("create_object",type="character",name="character")["save_id"]
rows=call("list_timelines")["timelines"]
limb=next(row["save_id"] for row in rows if "arm" in row["name"].lower() and
          call("configure_ik",save_id=row["save_id"])["bend_ik_supported"])
markers=[]
for index,(values,color) in enumerate((({"POS_Z":-10},"#EE7030"),({"POS_Y":6,"POS_Z":-10},"#30A0EE"))):
    markers.append(call("create_object",type="cube",name="bend marker "+str(index),parent_save_id=limb,
        values=dict(values,SCA_X=.18,SCA_Y=.18,SCA_Z=.18,RGB_MUL=color))["save_id"])
camera=call("create_object",type="camera",name="camera",
    values={"POS_X":0,"POS_Y":-125,"POS_Z":20,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
parent=call("create_object",type="controller",name="target scale",values={"POS_X":500})["save_id"]
target=call("create_object",type="controller",name="target orientation",parent_save_id=parent)["save_id"]
observer=call("create_object",type="controller",name="rotation observer",values={"POS_X":600})["save_id"]
target_points=[]
observer_points=[]
for axis in ("X","Y","Z"):
    target_points.append(call("create_object",type="controller",name=axis+" target basis",
        parent_save_id=target,values={"POS_"+axis:24})["save_id"])
    observer_points.append(call("create_object",type="controller",name=axis+" observer basis",
        parent_save_id=observer,values={"POS_"+axis:24})["save_id"])
rotation=call("add_modifier",save_id=observer,modifier="copy_rot",values={
    "ROT_TARGET":target,"COPY_ROT_BLEND":1,"COPY_ROT_X":True,"COPY_ROT_Y":True,"COPY_ROT_Z":True})["modifier_save_id"]
call("set_environment",ground_show=False,sky_clouds_show=False,wind=False)
call("set_playback",marker=0,playing=False)
seed=Path(call("project_action",action="save")["path"])
seed_bytes=seed.read_bytes()
doc=json.loads(seed_bytes)
next(row for row in doc["timelines"] if row["id"]==target)["scale_resize"]=False
project=seed.with_name("no-resize.miproject")
project.write_text(json.dumps(doc),encoding="utf-8")
assert call("project_action",action="open",path=str(project))["loaded"]
ids=[character,limb,camera,parent,target,observer,rotation,*markers,*target_points,*observer_points]
modes=("standard","realistic")

def sample(name):
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[camera])
    state=call("get_app_state")
    source=project.read_bytes()
    rows={sid:read(sid) for sid in ids}
    native=call("configure_ik",save_id=limb)
    positions=[rows[sid]["world_pos"] for sid in [limb,*markers]]
    target_basis=basis(target,target_points)
    observer_basis=basis(observer,observer_points)
    images={}
    for mode in modes:
        def render():
            result=call("render_camera_frame",raw=True,camera_save_id=camera,
                renderer=mode,frame=0,width=192,height=128,samples=2 if mode=="realistic" else 1)
            png=base64.b64decode(result["content"][1]["data"],validate=True)
            assert png.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II",png[16:24])==(192,128)
            return png
        image=render()
        assert render()==image
        (root/f"{name}-{mode}.png").write_bytes(image)
        images[mode]=image
    assert call("get_app_state")==state and {sid:read(sid) for sid in ids}==rows
    assert call("configure_ik",save_id=limb)==native and project.read_bytes()==source and seed.read_bytes()==seed_bytes
    print("native Bend-IK target scale sample",name,json.dumps({
        "positions":positions,"influence":native["bend_ik_influence"],"target_basis":target_basis,
        "observer_basis":observer_basis,"target_yz_dot":dot(target_basis[1],target_basis[2]),
        "authored":rows[limb]["values"].get("BEND_ANGLE_X",0),
        "png":{k:hashlib.sha256(v).hexdigest() for k,v in images.items()}},sort_keys=True),flush=True)
    return positions,images,target_basis,observer_basis,native

def same_pose(a,b):
    return a[0]==b[0] and a[1]==b[1]
def manual_pose(a,b):
    return all(near(p,q) for p,q in zip(a[0],b[0])) and a[1]==b[1]
def bend(angle):
    call("set_timeline_values",save_id=limb,frame=0,values={"BEND_ANGLE_X":angle})
def target_rotation(angle):
    call("set_timeline_values",save_id=target,frame=0,values={"ROT_X":angle})
def influence(amount):
    row=call("configure_ik",save_id=limb,frame=0,bend_ik_influence=amount)
    assert row["bend_ik_modifier_save_id"]==modifier and row["bend_ik_influence"]==amount

neutral=sample("manual-zero")
bend(22.5)
manual_half=sample("manual-half")
bend(45)
manual_full=sample("manual-full")
assert not same_pose(neutral,manual_full) and all(neutral[1][k]!=manual_full[1][k] for k in modes)
bend(0)
row=call("configure_ik",save_id=limb,frame=0,bend_ik_target_save_id=target,bend_ik_influence=1)
modifier=row["bend_ik_modifier_save_id"]
assert modifier
ids.append(modifier)
signs={}
for sign in (-1,1):
    target_rotation(45*sign)
    signs[sign]=sample("uniform-sign-"+str(sign))
matching=[sign for sign,result in signs.items() if manual_pose(result,manual_full)]
assert len(matching)==1,matching
sign=matching[0]
target_rotation(45*sign)
uniform=sample("uniform-full")
assert manual_pose(uniform,manual_full)
assert abs(dot(uniform[2][1],uniform[2][2]))<1e-5
influence(.5)
uniform_half=sample("uniform-half")
assert manual_pose(uniform_half,manual_half)
influence(1)
assert same_pose(sample("uniform-restored"),uniform)
call("set_timeline_values",save_id=parent,frame=0,values={"SCA_Y":2})
shear=sample("shear-full")
assert abs(dot(shear[2][1],shear[2][2]))>100 and shear[3]==uniform[3]
assert call("history_action",action="undo")["ok"]
assert sample("scale-undo")[:4]==uniform[:4]
assert call("history_action",action="redo")["ok"]
assert sample("scale-redo")[:4]==shear[:4]
project=Path(call("project_action",action="save")["path"])
authored=json.loads(project.read_bytes())
key=next(row for row in authored["timelines"] if row["id"]==modifier)["keyframes"]["0"]
assert key["BEND_IK_TARGET"]==target and key.get("BEND_IK_INFLUENCE",1)==1
assert call("project_action",action="open",path=str(project))["loaded"]
assert sample("shear-reopened")[:4]==shear[:4]

influence(.5)
shear_half=sample("shear-half")
assert shear_half[2:4]==shear[2:4]
influence(0)
bend(22.5)
zero=sample("shear-zero-authored")
assert manual_pose(zero,manual_half)
bend(0)
assert manual_pose(sample("shear-zero-neutral"),neutral)
influence(1)
target_rotation(60*sign)
distinct=sample("shear-positive-rotation")
assert not same_pose(distinct,shear) and all(distinct[1][mode]!=shear[1][mode] for mode in modes)
assert distinct[3]!=shear[3]
assert call("history_action",action="undo")["ok"]
assert sample("shear-positive-rotation-undo")[:4]==shear[:4]

results=[]
for name,observed,expected in (("full",shear,uniform),("half",shear_half,uniform_half)):
    results.append({"name":name,"exact_pose":observed[0]==expected[0],
        "delta":max(math.dist(p,q) for p,q in zip(observed[0],expected[0])),
        "exact_png":{k:observed[1][k]==expected[1][k] for k in modes}})
print("native Bend-IK target scale controls",json.dumps(results,sort_keys=True),flush=True)
assert all(row["exact_pose"] and all(row["exact_png"].values()) for row in results),"Bend-IK changed following only target scale"
print("native Bend-IK target scale preserves rotation-only influence, authored bend, render and history",flush=True)
