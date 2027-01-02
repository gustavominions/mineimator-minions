import argparse
import base64
import json
import math
import hashlib
import struct
from pathlib import Path
import urllib.request


parser = argparse.ArgumentParser(description="native zero-scale limit regression")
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


assert call("get_app_state")["assets_ready"]
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
call("project_action",action="new",name="zero scale resize",folder=str(root/"project"))
call("set_environment",ground_show=False,sky_clouds_show=False)
call("set_playback",tempo=24,marker=0,playing=False)

def visit(f):
    call("set_playback",marker=f,playing=False)

def key(sid,f,values):
    call("set_timeline_values",save_id=sid,frame=f,values=values|{"TRANSITION":"linear"})

def timeline(sid):
    return call("get_timeline",save_id=sid)

def create(kind,name,values,parent=None):
    args={"type":kind,"name":name,"values":values}
    if parent is not None:
        args["parent_save_id"]=parent
    return call("create_object",**args)["save_id"]

parent=create("folder","parent",{"POS_Z":8})
probe=create("controller","child marker",{"POS_X":10,"POS_Y":5,"POS_Z":2},parent)
child=create("cube","inherited prop",{"POS_X":10,"POS_Y":5,"POS_Z":2,"RGB_MUL":"#F04020"},parent)
markers=[create("controller","basis "+str(i),dict(zip(("POS_X","POS_Y","POS_Z"),[int(j==i) for j in range(3)])),child) for i in range(3)]
direct=create("cube","world prop",{"POS_Y":5,"POS_Z":10,"RGB_MUL":"#F04020"})
direct_markers=[create("controller","direct basis "+str(i),dict(zip(("POS_X","POS_Y","POS_Z"),[int(j==i) for j in range(3)])),direct) for i in range(3)]
camera=create("camera","observer",{"CAM_FOV":45})
call("camera_look_at",save_id=camera,frame=0,pos=[-25,-70,30],target=[5,5,10])
angles={k:float(f"{v:.5f}") for k,v in next(k for k in timeline(camera)["keyframes"] if k["frame"]==0)["values"].items() if k in ("ROT_X","ROT_Y","ROT_Z")}
if angles:
    key(camera,0,angles)
frames=(0,5,10,15,20)
effective={0:1,5:.005,10:0,15:.005,20:1}
for f in frames:
    x=effective[f]
    key(parent,f,{"SCA_X":x if x else .005})
    key(direct,f,{"POS_X":10*x,"SCA_X":x if x else .005,"VISIBLE":True})
    key(child,f,{"VISIBLE":False})
limits=[call("add_modifier",save_id=sid,modifier="limit_scale")["modifier_save_id"] for sid in (parent,direct)]
for f in frames:
    for sid in limits:
        key(sid,f,{"LIMIT_SCALE_MAX_ENABLED_X":f==10,"LIMIT_SCALE_MAX_X":0})

def authored_scale(sid):
    return {int(k["frame"]):k["values"].get("SCA_X",1) for k in timeline(sid)["keyframes"]}

expected_authored={f:effective[f] if effective[f] else .005 for f in frames}
authored_scales={"parent":authored_scale(parent),"direct":authored_scale(direct)}
assert all(scales==expected_authored for scales in authored_scales.values()),authored_scales
print("native zero scale authored keyframes "+json.dumps(authored_scales),flush=True)

def geometry(f):
    visit(f)
    for lim in limits:
        values=timeline(lim)["values"]
        assert values.get("LIMIT_SCALE_MAX_ENABLED_X",False)==(f==10),values
        assert values.get("LIMIT_SCALE_MAX_X",0)==0,values
    row={name:timeline(sid)["world_pos"] for name,sid in (("parent",parent),("probe",probe),("child",child),("direct",direct))}
    row["basis_points"]=[timeline(sid)["world_pos"] for sid in markers]
    row["direct_basis_points"]=[timeline(sid)["world_pos"] for sid in direct_markers]
    row["direct_evaluated_scale"]=timeline(direct)["values"].get("SCA_X",1)
    row["parent_evaluated_scale"]=timeline(parent)["values"].get("SCA_X",1)
    assert row["direct_evaluated_scale"]==effective[f] and row["parent_evaluated_scale"]==effective[f],row
    assert row["parent"]==[0,0,8],row
    target=[10*effective[f],5,10]
    assert math.dist(row["direct"],target)<1e-8,row
    return row

def capture(f,label):
    row=geometry(f)
    before=call("get_app_state")
    result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="standard",frame=f,width=384,height=216,samples=1)
    meta=json.loads(result["content"][0]["text"])
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert meta["camera_save_id"]==camera and meta["frame"]==f and struct.unpack(">II",png[16:24])==(384,216)
    assert call("get_app_state")==before
    (root/(label+".png")).write_bytes(png)
    return row,png

rows={}
direct_png={}
for f in frames:
    rows[f],direct_png[f]=capture(f,f"direct-{f:02}")
assert direct_png[0]!=direct_png[10],"direct collapsed reference must visibly differ from ordinary cube"
direct_repeats=[]
for i,f in enumerate((20,15,10,5,0,5,5,15,15,10,5,5,15)):
    row,png=capture(f,f"direct-repeat-{i:02}-{f:02}")
    direct_repeats.append({"frame":f,"row":row,"same_geometry":row==rows[f],
                           "same_png":png==direct_png[f],"sha256":hashlib.sha256(png).hexdigest()})
direct_report={"frames":[{"frame":f,"geometry":rows[f],"sha256":hashlib.sha256(direct_png[f]).hexdigest()} for f in frames],
               "repeats":direct_repeats,
               "same_scale_5_15":direct_png[5]==direct_png[15]}
(root/"direct-zero-lifecycle.json").write_text(json.dumps(direct_report,indent=2)+"\n")
print("native direct zero lifecycle "+json.dumps(direct_report),flush=True)
for f in (0,5,15,20):
    target=[10*effective[f],5,10]
    expected_points=[[target[0]+effective[f],target[1],target[2]],[target[0],target[1]+1,target[2]],[target[0],target[1],target[2]+1]]
    assert all(all(v is not None for v in a) and math.dist(a,b)<1e-8 for a,b in zip(rows[f]["direct_basis_points"],expected_points)),(f,rows[f],expected_points)
assert all(r["same_geometry"] and r["same_png"] for r in direct_repeats),direct_report
assert direct_png[0]==direct_png[20] and direct_png[5]==direct_png[15],direct_report
for f in frames:
    key(direct,f,{"VISIBLE":False})
    key(child,f,{"VISIBLE":True})
actual={}
actual_png={}
for f in frames:
    actual[f],actual_png[f]=capture(f,f"inherited-{f:02}")
    assert actual[f]==rows[f],(f,actual[f],rows[f])
    if f!=10:
        target=[10*effective[f],5,10]
        assert all(math.dist(actual[f][k],target)<1e-8 for k in ("probe","child")),(f,actual[f])
        expected_points=[[target[0]+effective[f],target[1],target[2]], [target[0],target[1]+1,target[2]], [target[0],target[1],target[2]+1]]
        assert all(math.dist(a,b)<1e-8 for a,b in zip(actual[f]["basis_points"],expected_points)),(f,actual[f],expected_points)
        assert actual_png[f]==direct_png[f],f
    print("native zero scale frame "+json.dumps({"frame":f,"geometry":actual[f],"direct_pixels_equal":actual_png[f]==direct_png[f]}),flush=True)
assert actual_png[0]!=actual_png[10] and actual_png[0]==actual_png[20] and actual_png[5]==actual_png[15]
for f in reversed(frames):
    row,png=capture(f,f"reverse-{f:02}")
    assert row==actual[f] and png==actual_png[f]

def authored(sid):
    return [{key:k[key] for key in k if key not in ("id","selected")} for k in timeline(sid)["keyframes"]]

before={sid:authored(sid) for sid in (parent,child,probe,direct,camera,*limits,*markers,*direct_markers)}
saved=call("project_action",action="save")
assert saved["saved"]
project=Path(saved["path"])
source=project.read_bytes()
assert call("project_action",action="open",path=str(project))["loaded"]
assert {sid:authored(sid) for sid in before}==before
assert authored_scale(parent)==expected_authored and authored_scale(direct)==expected_authored
for f in frames:
    row,png=capture(f,f"reopened-{f:02}")
    assert row==actual[f] and png==actual_png[f]
assert project.read_bytes()==source
report={"frames":[{"frame":f,"effective_x":effective[f],"geometry":actual[f],"direct_equal":actual_png[f]==direct_png[f],
                   "direct_sha256":hashlib.sha256(direct_png[f]).hexdigest(),"inherited_sha256":hashlib.sha256(actual_png[f]).hexdigest()} for f in frames],
        "scope":"native zero scale modifier is retained exactly; inherited and direct root reference should agree on finite world pivot and collapsed geometry"}
(root/"zero-scale-review.json").write_text(json.dumps(report,indent=2)+"\n")
assert all(actual[10][k]==[0,5,10] for k in ("probe","child")) and actual[10]["basis_points"]==[[0,5,10],[0,6,10],[0,5,11]] and actual[10]["direct_basis_points"]==actual[10]["basis_points"] and actual_png[10]==direct_png[10],report
print("native zero scale limit preserves finite inherited geometry",flush=True)
