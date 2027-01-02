import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
width,height=320,180
frames=tuple(range(4997,5004))
short_frames=(0,1,11,25,49,50,51,75,89,99,100)


def call(name,/,*,raw=False,**args):
    global rid
    rid+=1
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError",False),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError("native scene not ready")


def authored(sid):
    return [{k:v for k,v in key.items() if k not in ("id","selected")}
            for key in call("get_timeline",save_id=sid)["keyframes"]]


def curve(sid,**kwargs):
    result=call("set_keyframe_channel_curve",save_id=sid,frame=0,channel="POS_X",**kwargs)
    assert result["changed"],result
    return result


def camera(name,extent,duration):
    sid=call("create_object",type="camera",name=name,values={"POS_X":-extent,"POS_Y":-48,
        "POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
    for frame,x in ((0,-extent),(duration,extent)):
        call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":x,"TRANSITION":"linear"})
    return sid


def sample(sid,frame):
    call("set_playback",marker=frame,playing=False)
    row=call("get_timeline",save_id=sid)
    assert row["world_pos"][1:]==[-48,8],row
    x=row["world_pos"][0]
    assert math.isfinite(x)
    return x


def render(sid,frame,label):
    state=ready()
    result=call("render_camera_frame",raw=True,camera_save_id=sid,frame=frame,
                renderer="standard",width=width,height=height)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert png.startswith(bytes.fromhex("89504e470d0a1a0a"))
    assert struct.unpack(">II",png[16:24])==(width,height)
    assert call("get_app_state")==state
    (root/f"{label}-{frame}.png").write_bytes(png)
    return png


def captures(sid,label):
    return [render(sid,f,label) for f in frames]


def hash_images(images):
    return [hashlib.sha256(data).hexdigest() for data in images]


def cubic(a,b,t):
    u=1-t
    return 3*u*u*t*a+3*u*t*t*b+t*t*t


def reference(frame,duration,extent):
    fraction=frame/duration
    lo,hi=0.0,1.0
    for _ in range(60):
        mid=(lo+hi)*.5
        if cubic(.25,.75,mid)<fraction:
            lo=mid
        else:
            hi=mid
    return extent*(2*cubic(.1,.9,(lo+hi)*.5)-1)


def close(actual,expected):
    return all(math.isclose(a,b,abs_tol=1e-4,rel_tol=0) for a,b in zip(actual,expected))


ready()
call("project_action",action="new",name="channel curve smooth camera",folder=str(root/"scene"))
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     ambient_color="#FFFFFF",sky_color="#101010",sunlight_strength=0,brightness=1)
subject=call("create_object",type="cube",name="visible subject",values={"POS_Z":8,
             "RGB_MUL":"#F04020"})["save_id"]
long=camera("long move",1000,10000)
short=camera("short move",10,100)
call("select_timelines",save_ids=[subject])
call("set_playback",marker=5000,playing=False)
framing=call("get_camera_framing",camera_save_id=long,target_save_ids=[subject],width=width,height=height)
assert framing["targets"][0]["status"]=="in_frame" and framing["targets"][0]["safe80"],framing
plain_long=authored(long)
plain_short=authored(short)
shared=[sample(long,f) for f in frames]
assert close(shared,[-1000+f*.2 for f in frames]),shared
shared_images=captures(long,"shared")
assert len(set(shared_images))>1,"visible camera motion control failed"
curve(long,ease_in=[.25,.25],ease_out=[.75,.75])
diagonal=authored(long)
assert close([sample(long,f) for f in frames],shared)
assert captures(long,"diagonal")==shared_images
call("history_action",action="undo")
assert authored(long)==plain_long and authored(short)==plain_short
assert captures(long,"diagonal-undo")==shared_images
call("history_action",action="redo")
assert authored(long)==diagonal and authored(short)==plain_short
curve(long,ease_in=[.25,.1],ease_out=[.75,.9])
nonlinear=authored(long)
assert nonlinear!=diagonal and authored(short)==plain_short
assert [sample(long,f) for f in (0,5000,10000)]==[-1000,0,1000]
actual=[sample(long,f) for f in frames]
images=captures(long,"nonlinear")
assert captures(long,"nonlinear-repeat")==images
call("history_action",action="undo")
assert authored(long)==diagonal and authored(short)==plain_short
assert captures(long,"nonlinear-undo")==shared_images
call("history_action",action="redo")
assert authored(long)==nonlinear and authored(short)==plain_short
assert [sample(long,f) for f in frames]==actual
assert captures(long,"nonlinear-redo")==images
curve(short,ease_in=[.25,.1],ease_out=[.75,.9])
short_authored=authored(short)
assert authored(long)==nonlinear
short_actual=[sample(short,f) for f in short_frames]
assert [short_actual[short_frames.index(f)] for f in (0,50,100)]==[-10,0,10]
curve(short,ease_in=[.25,2],ease_out=[.75,2])
assert sample(short,50)==22.5 and authored(long)==nonlinear
call("history_action",action="undo")
assert authored(short)==short_authored and authored(long)==nonlinear
assert [sample(short,f) for f in short_frames]==short_actual
call("set_playback",marker=5000,playing=False)
saved=call("project_action",action="save")
assert saved["saved"]
path=Path(saved["path"])
source=path.read_bytes()
assert json.loads(source)["format"]==40
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
assert authored(long)==nonlinear and authored(short)==short_authored
assert [sample(long,f) for f in frames]==actual
assert [sample(short,f) for f in short_frames]==short_actual
assert captures(long,"nonlinear-reopened")==images
assert path.read_bytes()==source
long_expected=[reference(f,10000,1000) for f in frames]
short_expected=[reference(f,100,10) for f in short_frames]
report={"framing":framing,"frames":frames,"long_actual":actual,"long_expected":long_expected,
        "short_frames":short_frames,"short_actual":short_actual,"short_expected":short_expected,
        "shared_png":hash_images(shared_images),"nonlinear_png":hash_images(images),
        "shared_distinct":len(set(shared_images)),"nonlinear_distinct":len(set(images))}
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_CHANNEL_STUTTER_ORACLE",json.dumps(report,sort_keys=True),flush=True)
print("native channel endpoints, diagonal and shared controls, history and persistence verified",flush=True)
assert close(actual,long_expected) and close(short_actual,short_expected),report
assert all(a<b for a,b in zip(actual,actual[1:])) and len(set(images))>=4,report
print("native nonlinear channel camera movement follows continuous cubic timing",flush=True)
