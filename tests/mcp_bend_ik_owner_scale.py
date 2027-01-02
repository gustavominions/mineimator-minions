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

parser=argparse.ArgumentParser(description="native Bend-IK ignores owner scale in orientation")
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
call("project_action",action="new",name="bend-ik-owner-scale",folder=str(root/"scene"))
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
target=call("create_object",type="controller",name="target orientation",values={"POS_X":500})["save_id"]
call("set_environment",ground_show=False,sky_clouds_show=False,wind=False)
call("set_playback",marker=0,playing=False)
project=Path(call("project_action",action="save")["path"])
ids=[character,limb,camera,target,*markers]
modes=("standard","realistic")

def sample(name):
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[camera])
    state=call("get_app_state")
    source=project.read_bytes()
    rows={sid:read(sid) for sid in ids}
    native=call("configure_ik",save_id=limb)
    positions=[rows[sid]["world_pos"] for sid in [limb,*markers]]
    values=rows[limb]["values"]
    scale=[values.get("SCA_"+axis,1) for axis in ("X","Y","Z")]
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
    assert call("configure_ik",save_id=limb)==native and project.read_bytes()==source
    print("native Bend-IK owner scale sample",name,json.dumps({
        "positions":positions,"influence":native["bend_ik_influence"],"scale":scale,
        "authored":values.get("BEND_ANGLE_X",0),"target_rotation":rows[target]["values"].get("ROT_X",0),
        "png":{k:hashlib.sha256(v).hexdigest() for k,v in images.items()}},sort_keys=True),flush=True)
    return positions,images,scale,native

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
def scale(y,z):
    call("set_timeline_values",save_id=limb,frame=0,values={"SCA_Y":y,"SCA_Z":z})

manual={}
for angle in (0,22.5,45,60):
    bend(angle)
    manual[angle]=sample("uniform-manual-"+str(angle))
assert all(manual[0][1][k]!=manual[45][1][k] for k in modes)
bend(0)
row=call("configure_ik",save_id=limb,frame=0,bend_ik_target_save_id=target,bend_ik_influence=1)
modifier=row["bend_ik_modifier_save_id"]
assert modifier
ids.append(modifier)
signs={}
for sign in (-1,1):
    target_rotation(45*sign)
    signs[sign]=sample("uniform-sign-"+str(sign))
matching=[sign for sign,result in signs.items() if manual_pose(result,manual[45])]
assert len(matching)==1,matching
sign=matching[0]
target_rotation(45*sign)
uniform=sample("uniform-full")
assert manual_pose(uniform,manual[45])
influence(.5)
uniform_half=sample("uniform-half")
assert manual_pose(uniform_half,manual[22.5])
influence(1)
target_rotation(60*sign)
assert manual_pose(sample("uniform-positive"),manual[60])
target_rotation(45*sign)
assert same_pose(sample("uniform-restored"),uniform)

results=[]
for name,y,z in (("owner-y",2,1),("owner-z",1,2)):
    influence(0)
    scale(y,z)
    refs={}
    for angle in (0,22.5,45,60):
        bend(angle)
        refs[angle]=sample(name+"-manual-"+str(angle))
        assert refs[angle][2]==[1,y,z]
    assert all(refs[45][1][k]!=manual[45][1][k] for k in modes), "owner scale did not change visible geometry"
    assert all(refs[45][1][k]!=refs[0][1][k] for k in modes), "authored bend did not change scaled geometry"
    bend(0)
    assert same_pose(sample(name+"-zero"),refs[0])
    target_rotation(45*sign)
    influence(1)
    full=sample(name+"-full")
    assert full[2]==[1,y,z] and full[3]["bend_ik_influence"]==1
    influence(.5)
    half=sample(name+"-half")
    assert half[2]==[1,y,z] and half[3]["bend_ik_influence"]==.5
    assert call("history_action",action="undo")["ok"]
    assert sample(name+"-undo")[:3]==full[:3]
    assert call("history_action",action="redo")["ok"]
    assert sample(name+"-redo")[:3]==half[:3]
    influence(1)
    project=Path(call("project_action",action="save")["path"])
    authored=json.loads(project.read_bytes())
    key=next(row for row in authored["timelines"] if row["id"]==modifier)["keyframes"]["0"]
    assert key["BEND_IK_TARGET"]==target and key.get("BEND_IK_INFLUENCE",1)==1
    assert call("project_action",action="open",path=str(project))["loaded"]
    assert sample(name+"-reopened")[:3]==full[:3]
    target_rotation(60*sign)
    positive=sample(name+"-positive")
    assert not same_pose(positive,full) and all(positive[1][k]!=full[1][k] for k in modes)
    assert call("history_action",action="undo")["ok"]
    assert sample(name+"-positive-undo")[:3]==full[:3]
    for label,observed,angle in (("full",full,45),("half",half,22.5),("positive",positive,60)):
        expected=refs[angle]
        results.append({"case":name,"influence":label,
            "equivalent_pose":all(near(p,q) for p,q in zip(observed[0],expected[0])),
            "delta":max(math.dist(p,q) for p,q in zip(observed[0],expected[0])),
            "exact_png":{k:observed[1][k]==expected[1][k] for k in modes}})
    influence(0)
    bend(22.5)
    assert same_pose(sample(name+"-zero-authored"),refs[22.5])
    bend(0)
    scale(1,1)
    influence(1)
    assert same_pose(sample(name+"-uniform-restored"),uniform)

print("native Bend-IK owner scale controls",json.dumps(results,sort_keys=True),flush=True)
assert all(row["equivalent_pose"] and all(row["exact_png"].values()) for row in results),"Bend-IK differs from manual bend at same owner scale"
print("native Bend-IK owner scale preserves orientation-only influence and manual scaled geometry",flush=True)
