import argparse
import base64
import hashlib
import io
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

from PIL import Image

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--report",type=Path)
opts = parser.parse_args()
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
with tempfile.TemporaryDirectory(prefix="minions-fog-distant-lights-") as tmp:
    call("project_action",action="new",name="fog distant lights fixture",folder=tmp)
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
    far_pos={"POS_X":262144,"POS_Y":-64,"POS_Z":48}
    for n in range(32):
        sid=call("create_object",type="point_light",name=f"budget light {n:02d}",values={
            **far_pos,"LIGHT_RANGE":200,"LIGHT_STRENGTH":2,"LIGHT_VOLUME_STRENGTH":1,
            "LIGHT_COLOR":"#102040"})["save_id"]
        call("add_keyframe",save_id=sid,frame=0,values={"LIGHT_COLOR":"#102040"})
        lights.append(sid)
    call("set_light_shadows",targets=[{"save_id":sid,"shadows":False} for sid in lights])
    order=call("list_timelines",limit=128,compact=True)["timelines"]
    ordered=[row["save_id"] for row in order if row["save_id"] in lights]
    assert len(ordered)==len(set(ordered))==32 and set(ordered)==set(lights),ordered
    far,bright=ordered[:-1],ordered[-1]
    near=far[-1]
    def position(sid,x):
        call("set_timeline_values",save_id=sid,frame=0,values={"POS_X":x,"POS_Y":-64,"POS_Z":48})
        assert call("get_timeline",save_id=sid)["world_pos"]==[x,-64,48]
    for sid in ordered:
        live=call("get_timeline",save_id=sid)
        assert live["world_pos"]==[262144,-64,48] and not live["casts_shadows"] and not live["hide"],live
        assert live["values"]["LIGHT_RANGE"]==200 and live["values"]["LIGHT_STRENGTH"]==2
        assert all(live["renderer_visibility"].values()),live
    position(bright,-36)
    white=output(bright,color="#FFFFFF",strength=.5)
    assert white["color"]=="#FFFFFF" and white["strength"]==.5
    call("set_playback",marker=0,playing=False)
    saved=call("project_action",action="save")
    assert saved["saved"],saved
    project=Path(saved["path"])
    project_bytes=project.read_bytes()
    state=ready()
    assert not state["project_changed"] and state["timeline_marker"]==0,state
    timelines={sid:call("get_timeline",save_id=sid) for sid in ordered}
    verified=call("set_light_output_keys",targets=[{"save_id":sid,"frame":0,"color":"#FFFFFF" if sid==bright else "#102040"} for sid in ordered])
    assert verified["changed"]==0 and [row["save_id"] for row in verified["targets"]]==ordered,verified
    assert all(row["changed"] is False and row["frame"]==0 and row["volume_strength"]==1 and
               row["strength"]==(.5 if row["save_id"]==bright else 2) and
               row["color"]==("#FFFFFF" if row["save_id"]==bright else "#102040") for row in verified["targets"]),verified
    assert call("get_app_state")==state and project.read_bytes()==project_bytes
    assert {sid:call("get_timeline",save_id=sid) for sid in ordered}==timelines
    visibility(far,True)
    lit=render(camera)
    lit_repeat=render(camera)
    visibility([bright],True)
    dark=render(camera)
    dark_repeat=render(camera)
    informative=changed(dark,lit)
    visibility(far,False)
    crowded_off=render(camera)
    visibility([bright],False)
    crowded=render(camera)
    visibility([near],True)
    below=render(camera)
    visibility([near],False)
    position(near,-36)
    near_value=output(near,color="#102040",volume_strength=1,strength=20)
    assert near_value["color"]=="#102040" and near_value["strength"]==20 and near_value["volume_strength"]==1
    crowded_two=render(camera)
    visibility(far[:-1],True)
    near_plus_bright=render(camera)
    visibility([bright],True)
    near_only=render(camera)
    near_informative=changed(dark,near_only)
    near_additive=changed(lit,near_plus_bright)
    visibility(far[:-1],False)
    near_with_far=render(camera)
    visibility(ordered,True)
    control=render(camera)
    result={"neutral":{"lit":hashes(lit),"dark":hashes(dark),"below":hashes(below),
             "near_plus_bright":hashes(near_plus_bright),"near_only":hashes(near_only)},
             "crowded_off":hashes(crowded_off),"crowded":hashes(crowded),"crowded_two":hashes(crowded_two),
             "near_with_far":hashes(near_with_far),"informative":informative,
             "near_informative":near_informative,"near_additive":near_additive,
             "crowded_vs_lit":changed(lit,crowded),"crowded_two_vs_both":changed(near_plus_bright,crowded_two),
             "far_only_vs_dark":changed(dark,crowded_off),"near_with_far_vs_near":changed(near_only,near_with_far)}
    print("FOG_DISTANT_LIGHT_ORACLE",json.dumps(result,sort_keys=True),flush=True)
    if opts.report:
        opts.report.write_text(json.dumps(result,sort_keys=True),encoding="utf-8")
    assert lit_repeat==lit and dark_repeat==dark and control==dark
    assert informative["standard"]>64 and informative["realistic"]>64,informative
    assert crowded_off==dark,"distant point lights contribute independently"
    assert below==lit,"30 distant lights below cap must preserve useful light"
    assert near_informative["standard"]>64 and near_informative["realistic"]>64,near_informative
    assert near_additive["standard"]>64 and near_additive["realistic"]>64,near_additive
    assert near_with_far==near_only,"30 distant lights changed the reachable control"
    assert crowded==lit and crowded_two==near_plus_bright,(result["crowded_vs_lit"],result["crowded_two_vs_both"])
    print("native distant volumetric light budget preserves reachable lights and exact controls",flush=True)
