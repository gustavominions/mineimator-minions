import argparse
import base64
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

from PIL import Image

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--baseline", action="store_true")
parser.add_argument("--reference",type=Path)
parser.add_argument("--report",required=True,type=Path)
opts = parser.parse_args()
assert opts.baseline != bool(opts.reference)
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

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

def render(camera):
    state=ready()
    images={}
    for renderer in ("standard","realistic","quick"):
        result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer=renderer,
                    frame=0,width=160,height=120,samples=2)
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png[:8]==bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II",png[16:24])==(160,120)
        images[renderer]=png
    assert call("get_app_state")==state
    return images

def hashes(images):
    return {renderer:hashlib.sha256(png).hexdigest() for renderer,png in images.items()}

def changed(a,b):
    count={}
    for renderer in ("standard","realistic","quick"):
        first=Image.open(io.BytesIO(a[renderer])).convert("RGBA")
        second=Image.open(io.BytesIO(b[renderer])).convert("RGBA")
        assert first.size==second.size==(160,120)
        count[renderer]=sum(p!=q for p,q in zip(first.getdata(),second.getdata()))
    return count

def visibility(sids,hidden):
    for sid in sids:
        call("set_timeline_flags",save_id=sid,hide=hidden)

def output(sid,**values):
    result=call("set_light_output_keys",targets=[{"save_id":sid,"frame":0,**values}])
    assert len(result["targets"])==1 and result["targets"][0]["save_id"]==sid,result
    return result["targets"][0]

ready()
with tempfile.TemporaryDirectory(prefix="minions-fog-black-lights-") as tmp:
    call("project_action",action="new",name="fog black lights fixture",folder=tmp)
    camera=call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-200,80],target=[0,0,24])
    angles=call("get_timeline",save_id=camera)["values"]
    call("set_timeline_values",save_id=camera,values={axis:round(angles.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#000000",
         ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1)
    call("set_color_grading",gamma=2.2)
    assert call("get_color_grading")["gamma"]==2.2
    volume=call("create_object",type="cube",name="volume",values={"POS_Z":24,"SCA_X":5,"SCA_Y":5,
         "SCA_Z":5,"FOG_VOLUME_ENABLED":True,"FOG_VOLUME_DENSITY":.08,"FOG_VOLUME_SCATTERING":1,
         "FOG_VOLUME_ABSORPTION":0,"FOG_VOLUME_COLOR":"#FFFFFF"})["save_id"]
    lights=[]
    for n in range(32):
        sid=call("create_object",type="point_light",name=f"budget light {n:02d}",values={"POS_X":-36,
            "POS_Y":-64,"POS_Z":48,"LIGHT_RANGE":200,"LIGHT_STRENGTH":2,"LIGHT_VOLUME_STRENGTH":1,
            "LIGHT_COLOR":"#000000"})["save_id"]
        call("add_keyframe",save_id=sid,frame=0,values={"LIGHT_COLOR":"#000000"})
        lights.append(sid)
    shadows=call("set_light_shadows",targets=[{"save_id":sid,"shadows":False} for sid in lights])
    assert all(not call("get_timeline",save_id=sid)["casts_shadows"] for sid in lights)
    order=call("list_timelines",limit=128,compact=True)["timelines"]
    ordered=[row["save_id"] for row in order if row["save_id"] in lights]
    assert len(ordered)==len(set(ordered))==32 and set(ordered)==set(lights),ordered
    black,bright=ordered[:-1],ordered[-1]
    near=black[-1]
    print("FOG_LIGHT_NATIVE_ORDER",json.dumps(ordered),flush=True)
    white=output(bright,color="#FFFFFF",strength=.5)
    assert white["color"]=="#FFFFFF" and white["strength"]==.5
    call("set_playback",marker=0,playing=False)
    assert call("project_action",action="save")["saved"]
    visibility(black,True)
    visibility([bright],False)
    lit=render(camera)
    lit_repeat=render(camera)
    visibility([bright],True)
    dark=render(camera)
    dark_repeat=render(camera)
    informative=changed(dark,lit)
    visibility(black,False)
    black_only=render(camera)
    visibility([bright],False)
    blocked=render(camera)
    visibility([near],True)
    below=render(camera)
    visibility([near],False)

    control=output(near,color="#FFFFFF",volume_strength=0)
    assert control["color"]=="#FFFFFF" and control["volume_strength"]==0
    zero_volume=render(camera)
    near_value=output(near,color="#102040",volume_strength=1,strength=20)
    assert near_value["color"]=="#102040" and near_value["strength"]==20 and near_value["volume_strength"]==1
    near_blocked=render(camera)
    visibility(black[:-1],True)
    near_plus_bright=render(camera)
    visibility([bright],True)
    near_only=render(camera)
    near_informative=changed(dark,near_only)
    near_additive=changed(lit,near_plus_bright)
    visibility(black[:-1],False)
    near_only_with_black=render(camera)
    result={"neutral":{"lit":hashes(lit),"dark":hashes(dark),"below":hashes(below),
             "zero_volume":hashes(zero_volume),"near_plus_bright":hashes(near_plus_bright),"near_only":hashes(near_only)},
             "control_repeats":{"lit":hashes(lit_repeat),"dark":hashes(dark_repeat),"black_only":hashes(black_only),
             "near_only_with_black":hashes(near_only_with_black)},
             "blocked":hashes(blocked),"near_blocked":hashes(near_blocked),
             "informative":informative,"near_informative":near_informative,"near_additive":near_additive,
             "blocked_vs_dark":changed(dark,blocked),"near_blocked_vs_near_only":changed(near_only,near_blocked),
             "gamma":call("get_color_grading")["gamma"],"light_count":len(ordered),
             "white_strength":white["strength"],"near_color":near_value["color"],"near_strength":near_value["strength"]}
    print("FOG_BLACK_LIGHT_ORACLE",json.dumps(result,sort_keys=True),flush=True)
    opts.report.write_text(json.dumps(result,sort_keys=True),encoding="utf-8")
    assert lit_repeat==lit and dark_repeat==dark,"Native reference images are not repeat-exact"
    assert informative["standard"]>64 and informative["realistic"]>64,informative
    assert black_only==dark,"Black-only visible lights changed fog or surface"
    assert below==lit,"30 black lights below cap must preserve useful light"
    assert zero_volume==lit,"Zero-volume light consumed fog budget or changed pure fog"
    assert near_informative["standard"]>64 and near_informative["realistic"]>64,near_informative
    assert near_additive["standard"]>64 and near_additive["realistic"]>64,near_additive
    assert near_only_with_black==near_only,"zero-radiance lights changed near-black control"
    if opts.baseline:
        assert blocked==dark and near_blocked==near_only,(hashes(blocked),hashes(dark),hashes(near_blocked),hashes(near_only))
        print("native baseline reproduces zero-radiance light budget exhaustion",flush=True)
    else:
        reference=json.loads(opts.reference.read_text(encoding="utf-8"))
        assert reference["neutral"]==result["neutral"],(reference["neutral"],result["neutral"])
        assert blocked==lit and near_blocked==near_plus_bright,(hashes(blocked),hashes(lit),hashes(near_blocked),hashes(near_plus_bright))
        print("native volumetric light budget ignores only black radiance, exact lit and near-black controls passed",flush=True)
