import argparse
import base64
import hashlib
import io
import json
from pathlib import Path
import struct
import math
import time
import urllib.request

from PIL import Image

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
width,height=256,144
modes=("standard","realistic")

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return result if raw else json.loads(result["content"][0]["text"])

def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError("native scene not ready")


def render(camera,label):
    state=ready()
    images={}
    for renderer in modes:
        result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer=renderer,
                    frame=0,width=width,height=height,samples=2)
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png[:8]==bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II",png[16:24])==(width,height)
        (root/f"{label}-{renderer}.png").write_bytes(png)
        images[renderer]=png
    assert call("get_app_state")==state
    return images

def key(sid,**values):
    call("set_timeline_values",save_id=sid,frame=0,values=values)
    ready()

def output(sid,**values):
    result=call("set_light_output_keys",targets=[{"save_id":sid,"frame":0,**values}])
    assert len(result["targets"])==1 and result["targets"][0]["save_id"]==sid,result
    for k,v in values.items():
        assert result["targets"][0][k]==v,result
    ready()

def count(a,b,boxes):
    out={}
    for renderer in modes:
        first=Image.open(io.BytesIO(a[renderer])).convert("RGBA")
        second=Image.open(io.BytesIO(b[renderer])).convert("RGBA")
        assert first.size==second.size==(width,height)
        out[renderer]={name:sum(p!=q for p,q in zip(first.crop(box).getdata(),
                         second.crop(box).getdata())) for name,box in boxes.items()}
    return out

def hashes(images):
    return {mode:hashlib.sha256(png).hexdigest() for mode,png in images.items()}

ready()
call("project_action",action="new",name="spot cone fixture",folder=str(root/"scene"))
camera=call("create_object",type="camera",name="probe camera",
            values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-100,20],target=[0,0,20])
angles=call("get_timeline",save_id=camera)["values"]
call("set_timeline_values",save_id=camera,values={axis:round(angles.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
call("set_environment",sunlight_strength=0,sunlight_volume_strength=0,sunlight_color="#000000",
     ambient_color="#303030",sky_color="#101010",ground_show=False,sky_clouds_show=False,
     fog_show=False,sky_time=45,twilight=False,wind=False,wind_strength=0,brightness=1)
call("set_color_grading",gamma=2.2)
light=call("create_object",type="spot_light",name="spot",values={"POS_Y":-40,"POS_Z":20,
     "ROT_X":0,"ROT_Y":0,"ROT_Z":0,"LIGHT_RANGE":100,"LIGHT_SIZE":0,"LIGHT_STRENGTH":0,
     "LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFFFFF","LIGHT_SPOT_RADIUS":60,
     "LIGHT_SPOT_SHARPNESS":.75})["save_id"]
call("add_keyframe",save_id=light,frame=0,values={"LIGHT_STRENGTH":0})
call("set_light_shadows",targets=[{"save_id":light,"shadows":False}])
assert not call("get_timeline",save_id=light)["casts_shadows"]
probes={}
positions={"center":0,"ring_left":-17,"ring_right":17,"outside_left":-30,"outside_right":30}
for name,x in positions.items():
    sid=call("create_object",type="cube",name=name,values={"POS_X":x,"POS_Z":20,
         "SCA_X":.3,"SCA_Y":.3,"SCA_Z":.3,"RGB_MUL":"#808080","ROUGHNESS":1,
         "FOG_VOLUME_ENABLED":False,"FOG_VOLUME_DENSITY":.08,"FOG_VOLUME_SCATTERING":1,
         "FOG_VOLUME_ABSORPTION":0,"FOG_VOLUME_COLOR":"#FFFFFF",
         "FOG_VOLUME_EXTINCTION_COLOR":"#FFFFFF","WIND_INFLUENCE":0})["save_id"]
    pivot=call("set_rotation_pivot",save_id=sid,position=[0,0,0],enabled=True)
    assert pivot["enabled"] and pivot["effective_position"]==[0,0,0],pivot
    assert call("get_timeline",save_id=sid)["world_pos"]==[x,0,20]
    probes[name]=sid
call("set_playback",marker=0,playing=False)
call("select_timelines",save_ids=[])
framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=list(probes.values()),
             width=width,height=height)
assert framing["width"]==width and framing["height"]==height and framing["vertical_fov"]==45,framing
by_id={row["save_id"]:row for row in framing["targets"]}
boxes={}
for name,sid in probes.items():
    row=by_id[sid]
    assert row["status"]=="in_frame" and row["safe80"],row
    x,y=math.floor(row["uv"][0]*width),math.floor(row["uv"][1]*height)
    boxes[name]=(x-1,y-1,x+2,y+2)
assert len(set(boxes.values()))==len(probes)
print("SPOT_CONE_NATIVE_FRAMING",json.dumps({"framing":framing,"rois":boxes}),flush=True)
surface_off=render(camera,"surface-off")
for sid in probes.values():
    call("set_timeline_flags",save_id=sid,hide=True)
blank=render(camera,"blank")
for sid in probes.values():
    call("set_timeline_flags",save_id=sid,hide=False)
assert render(camera,"surface-off-repeat")==surface_off
output(light,strength=3)
surface=render(camera,"surface-narrow")
key(light,LIGHT_SPOT_SHARPNESS=0)
surface_soft=render(camera,"surface-soft")
key(light,LIGHT_SPOT_SHARPNESS=.75)
assert render(camera,"surface-narrow-repeat")==surface

for sid in probes.values():
    call("set_timeline_values",save_id=sid,values={"FOG_VOLUME_ENABLED":True})
    assert call("get_timeline",save_id=sid)["values"]["FOG_VOLUME_ENABLED"]
output(light,volume_strength=1)
call("set_playback",marker=0,playing=False)
call("select_timelines",save_ids=[])
saved=call("project_action",action="save")
assert saved["saved"]
path=Path(saved["path"])
source=path.read_bytes()
narrow=render(camera,"volume-narrow")
assert render(camera,"volume-narrow-repeat")==narrow
output(light,volume_strength=0)
dark=render(camera,"volume-off")
assert render(camera,"volume-off-repeat")==dark
call("history_action",action="undo")
assert render(camera,"volume-undone")==narrow
call("history_action",action="redo")
assert render(camera,"volume-redone")==dark
call("history_action",action="undo")
key(light,LIGHT_SPOT_RADIUS=120)
wide=render(camera,"volume-wide")
call("history_action",action="undo")
assert render(camera,"volume-wide-undone")==narrow
call("history_action",action="redo")
assert render(camera,"volume-wide-redone")==wide
call("history_action",action="undo")
assert path.read_bytes()==source
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
assert render(camera,"volume-reopened")==narrow
assert path.read_bytes()==source
values=call("get_timeline",save_id=light)["values"]
assert values["LIGHT_SPOT_RADIUS"]==60 and values["LIGHT_SPOT_SHARPNESS"]==.75
state=call("get_app_state")
readback=call("set_light_output_keys",targets=[{"save_id":light,"frame":0,"strength":3}])
assert readback["changed"]==0 and len(readback["targets"])==1,readback
row=readback["targets"][0]
assert row["save_id"]==light and row["frame"]==0 and not row["changed"],readback
assert row["strength"]==3 and row["volume_strength"]==1,readback
assert call("get_app_state")==state and path.read_bytes()==source
key(light,LIGHT_SPOT_SHARPNESS=0)
soft_volume=render(camera,"volume-soft")
call("history_action",action="undo")
assert render(camera,"volume-soft-undone")==narrow
key(light,LIGHT_SPOT_SHARPNESS=1)
hard_volume=render(camera,"volume-hard")
call("history_action",action="undo")
assert render(camera,"volume-hard-undone")==narrow
assert path.read_bytes()==source
metrics={"surface_present":count(surface_off,blank,boxes),
         "surface":count(surface,surface_off,boxes),"surface_soft":count(surface_soft,surface_off,boxes),
         "narrow":count(narrow,dark,boxes),"wide":count(wide,dark,boxes),
         "soft_volume":count(soft_volume,dark,boxes),"hard_volume":count(hard_volume,dark,boxes)}
report={"metrics":metrics,"rois":boxes,"framing":framing,"images":{
        name:hashes(image) for name,image in (("surface_off",surface_off),("surface",surface),("surface_soft",surface_soft),
                                              ("dark",dark),("narrow",narrow),("wide",wide),("soft_volume",soft_volume),("hard_volume",hard_volume))}}
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("SPOT_CONE_NATIVE_ORACLE",json.dumps(report,sort_keys=True),flush=True)
inside=("center","ring_left","ring_right")
outside=("outside_left","outside_right")
for mode in modes:
    assert all(metrics["surface_present"][mode][name]>0 for name in probes),metrics
    for label in ("surface","surface_soft","wide"):
        assert all(metrics[label][mode][name]>0 for name in inside),(mode,label,metrics)
    for label in ("surface","surface_soft","narrow"):
        assert all(metrics[label][mode][name]==0 for name in outside),(mode,label,metrics)
    assert metrics["narrow"][mode]["center"]>0,metrics
    assert all(metrics["wide"][mode][name]>0 for name in probes),metrics
    for label in ("soft_volume","hard_volume"):
        assert all(metrics[label][mode][name]>0 for name in inside),metrics
        assert all(metrics[label][mode][name]==0 for name in outside),metrics
print("native spot cone surface and wide volume controls passed",flush=True)
assert all(metrics["narrow"][mode][name]>0 for mode in modes for name in ("ring_left","ring_right")),metrics
print("native spot volume authored cone support verified",flush=True)
