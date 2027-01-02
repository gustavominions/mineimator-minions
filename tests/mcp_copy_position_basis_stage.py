import argparse
import base64
import json
import math
import hashlib
import struct
from pathlib import Path
import urllib.request


parser = argparse.ArgumentParser(description="keyframe curve regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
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
    if not error and not raw:
        return json.loads(result["content"][0]["text"])
    return result


def set_curve(tl, channel, frame=0, **kwargs):
    return call("set_keyframe_channel_curve", save_id=tl, frame=frame, channel=channel, **kwargs)


def authored(tl):
    return [{key: k[key] for key in k if key not in ("id", "selected")}
            for k in call("get_timeline", save_id=tl)["keyframes"]]


def pose(tl, frame):
    call("set_playback", marker=frame, playing=False)
    return call("get_timeline", save_id=tl)["values"]


def save_format(expected):
    path = Path(call("project_action", action="save")["path"])
    root = json.loads(path.read_text())
    assert root["format"] == expected, root["format"]
    return path, root


assert call("get_app_state")["assets_ready"]

root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
call("project_action",action="new",name="copy position parent basis",folder=str(root/"project"))
call("set_environment",ground_show=False,sky_clouds_show=False)
call("set_playback",tempo=24,marker=0,playing=False)

def visit(f):
    call("set_playback",marker=f,playing=False)

def key(sid,f,values):
    call("set_timeline_values",save_id=sid,frame=f,values=values|{"TRANSITION":"linear"})

def pos(sid):
    return call("get_timeline",save_id=sid)["world_pos"]

def create(kind,name,values,parent=None):
    args={"type":kind,"name":name,"values":values}
    if parent is not None:
        args["parent_save_id"]=parent
    return call("create_object",**args)["save_id"]

parent=create("folder","scaled parent",{"POS_Z":8})
probes=[create("controller","basis "+str(i),dict(zip(("POS_X","POS_Y","POS_Z"),[int(j==i) for j in range(3)])),parent) for i in range(3)]
follower=create("cube","copied prop",{"RGB_MUL":"#F04020"},parent)
target=create("controller","world target",{"POS_X":18,"POS_Y":5,"POS_Z":20})
camera=create("camera","observer",{"CAM_FOV":45})
call("camera_look_at",save_id=camera,frame=0,pos=[10,-70,30],target=[10,0,8])
k=next(k for k in call("get_timeline",save_id=camera)["keyframes"] if k["frame"]==0)
angles={k:float(f"{v:.5f}") for k,v in k["values"].items() if k in ("ROT_X","ROT_Y","ROT_Z")}
if angles:
    key(camera,0,angles)
frames=(0,5,10,15,20,25,30,35)
finite_frames=(0,5,10,20,25,30,35)
scale={0:1,5:.02,10:.005,15:.005,20:.005,25:.005,30:.02,35:.005}
for f in frames:
    s=scale[f]
    key(parent,f,{"SCA_X":s,"SCA_Y":s,"SCA_Z":s})
    key(follower,f,{"SCA_X":1/s,"SCA_Y":1/s,"SCA_Z":1/s,
                     "POS_X":0 if f in (15,20,25) else (4/s if f==35 else (200 if f==30 else 18/s)),
                     "POS_Y":0 if f in (15,20,25) else 5/s,"POS_Z":0})
limit_scale=call("add_modifier",save_id=parent,modifier="limit_scale")["modifier_save_id"]
for f in frames:
    key(limit_scale,f,{"LIMIT_SCALE_MAX_ENABLED_X":f==15,"LIMIT_SCALE_MAX_X":0})
def basis(f):
    visit(f)
    origin=pos(parent)
    axes=[[p-o for p,o in zip(pos(sid),origin)] for sid in probes]
    assert origin==[0,0,8],origin
    expected=[0,scale[f],scale[f]] if f==15 else [scale[f]]*3
    assert all(abs(v-(expected[i] if i==j else 0))<1e-9 for i,row in enumerate(axes) for j,v in enumerate(row)),(f,axes,expected)
    return {"origin":origin,"axes":axes,"determinant":axes[0][0]*axes[1][1]*axes[2][2]}
def singular():
    visit(15)
    origin=pos(parent)
    values=call("get_timeline",save_id=limit_scale)["values"]
    rows=[pos(sid) for sid in probes]
    assert origin==[0,0,8] and values["LIMIT_SCALE_MAX_ENABLED_X"]
    assert values.get("LIMIT_SCALE_MAX_X",0)==0,values
    assert any(v is None for row in rows for v in row),rows
    return {"origin":origin,"probe_world_positions":rows,"follower":pos(follower),
            "target":pos(target),"limit_scale_values":values,
            "scope":"explicit scale limit zero produces nonfinite native child coordinates; no finite basis or visual claim"}

def capture(f,label):
    visit(f)
    before=call("get_app_state")
    row=basis(f)
    row["follower"]=pos(follower)
    row["target"]=pos(target)
    assert row["target"]==[18,5,20]
    framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=[follower,target],width=384,height=216)
    assert [r["save_id"] for r in framing["targets"]]==[follower,target]
    assert all(r["safe90"] and r["status"]=="in_frame" for r in framing["targets"]),framing
    result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="standard",frame=f,width=384,height=216,samples=1)
    meta=json.loads(result["content"][0]["text"])
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert meta["camera_save_id"]==camera and meta["frame"]==f and struct.unpack(">II",png[16:24])==(384,216)
    assert call("get_app_state")==before
    (root/(label+".png")).write_bytes(png)
    return row,png
expected={0:[18,5,8],5:[18,5,8],10:[18,5,8],15:[0,0,8],20:[0,0,8],25:[0,0,8],30:[4,5,8],35:[4,5,8]}
manual={}
manual_png={}
for f in finite_frames:
    manual[f],manual_png[f]=capture(f,f"manual-{f:02}")
    assert math.dist(manual[f]["follower"],expected[f])<1e-8,(f,manual[f])
assert manual[0]["determinant"]==1 and manual[5]["determinant"]>1e-6 and 0<manual[10]["determinant"]<1e-6
singular_manual=singular()
print("native singular manual diagnostic "+json.dumps(singular_manual),flush=True)
assert manual_png[0]!=manual_png[20] and manual_png[10]!=manual_png[20],"visible manual prop must move"
visit(0)
for f in frames:
    key(follower,f,{"POS_X":0,"POS_Y":0,"POS_Z":0})
copy=call("add_modifier",save_id=follower,modifier="copy_pos")["modifier_save_id"]
for f in frames:
    key(copy,f,{"POS_TARGET":target,"COPY_POS_X":True,"COPY_POS_Y":True,"COPY_POS_Z":False,
                "COPY_POS_CHILD":False,"COPY_POS_BLEND":0 if f==20 else 1})
limit_pos=call("add_modifier",save_id=follower,modifier="limit_pos")["modifier_save_id"]
for f in frames:
    key(limit_pos,f,{"LIMIT_POS_MAX_ENABLED_X":f in (25,30,35),"LIMIT_POS_MAX_X":4 if f==35 else 200})
result={}
images={}
for f in finite_frames:
    result[f],images[f]=capture(f,f"copy-{f:02}")
    assert result[f]["axes"]==manual[f]["axes"] and result[f]["target"]==manual[f]["target"]
    values=call("get_timeline",save_id=copy)["values"]
    assert values["POS_TARGET"]==target and values.get("COPY_POS_X",True) and values.get("COPY_POS_Y",True)
    assert not values.get("COPY_POS_Z",False) and not values.get("COPY_POS_CHILD",False)
    assert values.get("COPY_POS_BLEND",1)==(0 if f==20 else 1),values
    local=call("get_timeline",save_id=limit_pos)["values"]
    assert local.get("LIMIT_POS_MAX_ENABLED_X",False)==(f in (25,30,35)),local
    assert local["LIMIT_POS_MAX_X"]==(4 if f==35 else 200),local
for f in (0,5,10,20,35):
    assert math.dist(result[f]["follower"],expected[f])<1e-8 and images[f]==manual_png[f],(f,result[f])
for f,manual_frame in ((25,10),(30,5)):
    assert math.dist(result[f]["follower"],[18,5,8])<1e-8 and images[f]==manual_png[manual_frame],(f,result[f])
    assert images[f]!=manual_png[f]
singular_copy=singular()
assert singular_copy["probe_world_positions"]==singular_manual["probe_world_positions"]
print("native singular copy diagnostic "+json.dumps(singular_copy),flush=True)
assert result[25]["determinant"]>0
assert result[10]["determinant"]<1e-6
for f in reversed(finite_frames):
    row,png=capture(f,f"reverse-{f:02}")
    assert row==result[f] and png==images[f]
authored_rows={sid:authored(sid) for sid in (parent,follower,target,camera,copy,limit_pos,limit_scale)}
saved=call("project_action",action="save")
assert saved["saved"]
project=Path(saved["path"])
source=project.read_bytes()
assert call("project_action",action="open",path=str(project))["loaded"]
assert {sid:authored(sid) for sid in authored_rows}==authored_rows
for f in finite_frames:
    row,png=capture(f,f"reopened-{f:02}")
    assert row==result[f] and png==images[f]
assert singular()==singular_copy
assert project.read_bytes()==source
report={"frames":[{"frame":f,"basis":result[f]["axes"],"determinant":result[f]["determinant"],
                  "manual":manual[f]["follower"],"copy":result[f]["follower"],"target":result[f]["target"],
                  "copy_blend":0 if f==20 else 1,"local_x_limit_enabled":f in (25,30,35),"local_x_limit":4 if f==35 else 200,
                  "manual_rgb_match":manual_png[f]==images[f],
                  "position_error":math.dist(manual[f]["follower"],result[f]["follower"]),
                  "copy_sha256":hashlib.sha256(images[f]).hexdigest()} for f in finite_frames],
        "singular_manual":singular_manual,"singular_copy":singular_copy,
        "scope":"native world probe and actual copy basis observed separately; tiny unbounded copy matches direct; max4 positive and max200 physical-local discrepancy; singular nonfinite recorded separately"}
(root/"copy-position-basis-review.json").write_text(json.dumps(report,indent=2)+"\n")
print("native Copy Position parent basis baseline "+json.dumps(report),flush=True)
assert math.dist(result[10]["follower"],expected[10])<1e-8 and images[10]==manual_png[10],report
print("native Copy Position actual parent basis diagnostic controls passed",flush=True)
