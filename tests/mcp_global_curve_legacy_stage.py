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
call("project_action",action="new",name="global curve motion",folder=str(root/"project"))
call("set_environment",ground_show=False,sky_clouds_show=False)
call("set_playback",tempo=24,marker=0,playing=False)
target=call("create_object",type="cube",name="motion subject",values={"POS_X":10,"POS_Z":8,"RGB_MUL":"#f04020"})["save_id"]
camera=call("create_object",type="camera",name="motion camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,frame=0,pos=[510,-35,12],target=[510,0,8])
camera_key=next(k for k in call("get_timeline",save_id=camera)["keyframes"] if k["frame"]==0)
angles={k:float(f"{v:.5f}") for k,v in camera_key["values"].items() if k in ("ROT_X","ROT_Y","ROT_Z")}
if angles:
    call("set_timeline_values",save_id=camera,frame=0,values=angles)
for f,x in ((0,10),(10000,1010)):
    call("add_keyframe",save_id=target,frame=f,values={"POS_X":x,"POS_Z":8})
shared=call("set_keyframe_curve",save_id=target,frame=0,ease_in=[.25,.1],ease_out=[.75,.9])
global_keys=authored(target)
camera_keys=authored(camera)
assert global_keys[0]["curve"]["transition"]=="bezier"
assert global_keys[0]["curve"]["ease_in"]==[.25,.1] and global_keys[0]["curve"]["ease_out"]==[.75,.9]

def casteljau(a,b,c,d,t):
    ab=a+(b-a)*t
    bc=b+(c-b)*t
    cd=c+(d-c)*t
    abc=ab+(bc-ab)*t
    bcd=bc+(cd-bc)*t
    return abc+(bcd-abc)*t

def expected_x(frame,legacy=False):
    t=frame/10000
    if t in (0,1):
        return 10+1000*t
    low,high,u=0.,1.,.5
    for _ in range(10 if legacy else 80):
        x=casteljau(0,.25,.75,1,u)
        if legacy and abs(t-x)<.001:
            break
        if t>x:
            low=u
        else:
            high=u
        u=(low+high)/2
    return 10+1000*casteljau(0,.1,.9,1,u)

frames=[4996,4997,4998,4999,4999.5,5000,5000.5,5001,5002,5003,5004]
integer_frames=[f for f in frames if int(f)==f]
def world_x(f):
    call("set_playback",marker=f,playing=False)
    row=call("get_timeline",save_id=target)
    x=row["world_pos"][0]
    assert abs(x-row["values"]["POS_X"])<1e-8
    return x

def take(prefix):
    values={}
    images={}
    for f in [0]+frames+[10000]:
        x=world_x(f)
        values[f]=x
        if f in (0,10000):
            continue
        state=call("get_app_state")
        framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=[target],width=384,height=216)
        assert len(framing["targets"])==1 and framing["targets"][0]["save_id"]==target
        assert framing["targets"][0]["safe90"] and framing["targets"][0]["status"]=="in_frame",framing
        result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="standard",frame=f,width=384,height=216,samples=1)
        meta=json.loads(result["content"][0]["text"])
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert meta["camera_save_id"]==camera and meta["frame"]==f and struct.unpack(">II",png[16:24])==(384,216)
        assert call("get_app_state")==state
        images[f]=png
        (root/(prefix+"-"+str(f)+".png")).write_bytes(png)
    assert values[0]==10 and values[10000]==1010
    return values,images

original,original_data=save_format(38)
original_bytes=original.read_bytes()
a,a_images=take("global")
assert all(abs(x-expected_x(f,True))<1e-8 for f,x in a.items()),a
assert len(set(a[f] for f in frames))==1 and len(set(a_images.values()))==1,"legacy midpoint plateau not reproduced"
assert authored(target)==global_keys and authored(camera)==camera_keys and original.read_bytes()==original_bytes
assert call("project_action",action="open",path=str(original))["loaded"]
a_reopened,a_reopened_images=take("global-reopened")
assert a_reopened==a and a_reopened_images==a_images and original.read_bytes()==original_bytes

variant_dir=root/"independent-copy"
saved=call("project_action",action="save_as",name="independent-copy",folder=str(variant_dir))
assert saved["saved"]
variant=Path(call("get_app_state")["project_file"])
assert variant.parent.resolve()==variant_dir.resolve() and variant!=original and original.read_bytes()==original_bytes
assert authored(target)==global_keys and authored(camera)==camera_keys
assert set_curve(target,"POS_X",ease_in=[.25,.1],ease_out=[.75,.9])["changed"]
independent_keys=authored(target)
assert independent_keys[0]["curve"]==global_keys[0]["curve"]
b,b_images=take("independent")
assert all(abs(x-expected_x(f))<1e-6 for f,x in b.items()),b
assert all(b[x]<b[y] for x,y in zip(frames,frames[1:]))
assert len({b_images[f] for f in integer_frames})==len(integer_frames),"exact independent motion not visibly distinct"
assert b_images[5000]==a_images[5000],"same midpoint must render identically"
call("history_action",action="undo")
assert authored(target)==global_keys
undo,undo_images=take("undo-global")
assert undo==a and undo_images==a_images
call("history_action",action="redo")
assert authored(target)==independent_keys
redo,redo_images=take("redo-independent")
assert redo==b and redo_images==b_images
variant_path,variant_data=save_format(40)
variant_bytes=variant_path.read_bytes()
assert variant_path.samefile(variant) and original.read_bytes()==original_bytes
assert call("project_action",action="open",path=str(variant))["loaded"]
assert authored(target)==independent_keys and authored(camera)==camera_keys
b_reopened,b_reopened_images=take("independent-reopened")
assert b_reopened==b and b_reopened_images==b_images and variant.read_bytes()==variant_bytes and original.read_bytes()==original_bytes
assert set_curve(target,"POS_X",clear=True)["changed"]
assert authored(target)==global_keys
cleared,cleared_images=take("cleared-global")
assert cleared==a and cleared_images==a_images and variant.read_bytes()==variant_bytes
report={"duration_frames":10000,"handles":[[.25,.1],[.75,.9]],
        "samples":[{"frame":f,"global":a[f],"independent":b[f],"exact":expected_x(f),
                    "global_error":a[f]-expected_x(f),
                    "global_sha256":hashlib.sha256(a_images[f]).hexdigest() if f in a_images else None,
                    "independent_sha256":hashlib.sha256(b_images[f]).hexdigest() if f in b_images else None} for f in [0]+frames+[10000]],
        "legacy_unique_midpoint_positions":len(set(a[f] for f in frames)),
        "legacy_unique_midpoint_pngs":len(set(a_images.values())),
        "independent_unique_integer_pngs":len({b_images[f] for f in integer_frames}),
        "scope":"native legacy global Bezier tolerance versus independent exact channel; no change to project interpolation"}
(root/"global-curve-review.json").write_text(json.dumps(report,indent=2)+"\n")
print("native global Bezier legacy precision versus independent exact "+json.dumps(report),flush=True)
print("native global Bezier legacy plateau and independent exact progression verified",flush=True)
