import argparse
import base64
import hashlib
import json
import re
from pathlib import Path
import shutil
import struct
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
parser.add_argument("--preset",required=True,type=Path)
parser.add_argument("--native-log",type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
frames=tuple(range(13))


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


def trace_offset():
    return opts.native_log.stat().st_size if opts.native_log else 0


def trace_since(offset):
    if not opts.native_log:
        return {}
    with opts.native_log.open("rb") as stream:
        stream.seek(offset)
        text=stream.read().decode("utf-8",errors="replace")
    rows=[tuple(map(int,row)) for row in re.findall(r"NATIVE_PARTICLE_LIFETIME_STEP marker=(\d+) step=(\d+) count=(\d+) lifetime=(\d+)",text)]
    assert rows, text[-4000:]
    return {step:count for marker,step,count,lifetime in rows if marker==step and step in frames}


def capture(sid,camera,label):
    offset=trace_offset()
    images={}
    for frame in frames:
        state=call("set_playback",marker=frame,playing=False)
        assert state["timeline_marker"]==frame and state["timeline_repeat_mode"]=="off",state
        assert call("get_timeline",save_id=sid)["world_pos"]==[0,0,24]
        time.sleep(.25)
        image=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
                   renderer="standard",width=192,height=128,samples=2)
        png=base64.b64decode(image["content"][1]["data"],validate=True)
        assert png.startswith(bytes.fromhex("89504e470d0a1a0a"))
        assert struct.unpack(">II",png[16:24])==(192,128)
        (root/f"{label}-{frame}.png").write_bytes(png)
        images[frame]=png
    return images,trace_since(offset)


ready()
source=opts.preset.read_bytes()
preset=root/"rain.miparticles"
shutil.copyfile(opts.preset,preset)
call("project_action",action="new",name="particle lifetime fixture",folder=str(root/"scene"))
state=call("set_playback",marker=0,tempo=60,playing=False,repeat="off")
assert state["project_tempo"]==60,state
imported=call("import_asset_to_scene",path=str(preset))
assert imported["ok"] and imported["created_count"]==1,imported
sid=imported["created_timelines"][0]["save_id"]
settings=call("configure_particles",save_id=sid,spawn_constant=False,spawn_amount=40,
        spawn_region_use=True,spawn_region_type="box",spawn_region_box_size=[40,40,0],
        destroy_at_amount=False,destroy_at_time=False,destroy_at_time_seconds=.05)
assert not settings["spawn_constant"] and settings["spawn_amount"]==40 and not settings["destroy_at_amount"],settings
assert settings["destroy_at_time_seconds"]==.05,settings
for frame,spawn,clear in ((0,False,False),(5,True,False),(6,False,False),(10,False,True),(12,False,False)):
    call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":0,"POS_Y":0,"POS_Z":24,
        "SPAWN":spawn,"FREEZE":False,"CLEAR":clear,"CUSTOM_SEED":True,"SEED":5837})
camera=call("create_object",type="camera",name="particle camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,0,24])
assert call("get_timeline",save_id=camera)["world_pos"]==[0,-100,24]
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False)
original=authored(sid)
assert [k["frame"] for k in original]==[0,5,6,10,12]
assert call("project_action",action="save")["saved"]
control,control_count=capture(sid,camera,"control")
assert all(control[f]==control[0] for f in (1,2,3,4,10,11,12))
assert all(control[f]!=control[0] for f in (5,6,7,8,9)), "native lifetime disabled control did not survive"
if opts.native_log:
    assert all(control_count[f]==40 for f in range(5,10)),control_count
    assert all(control_count[f]==0 for f in (1,2,3,4,10,11,12)),control_count

call("set_playback",marker=0,playing=False)
settings=call("configure_particles",save_id=sid,destroy_at_time=True)
assert settings["destroy_at_time"] and settings["destroy_at_time_seconds"]==.05,settings
saved=call("project_action",action="save")
assert saved["saved"]
path=Path(saved["path"])
saved_bytes=path.read_bytes()
doc=json.loads(saved_bytes)
timeline=next(t for t in doc["timelines"] if t["id"]==sid)
particles=next(t for t in doc["templates"] if t["id"]==timeline["temp"])["particles"]
assert particles["destroy_at_time"] and particles["destroy_at_time_seconds"]==.05
assert not particles["destroy_at_time_israndom"] and not particles["destroy_at_amount"],particles
expired,expired_count=capture(sid,camera,"expired")
assert all(expired[f]==control[f] for f in (0,1,2,3,4,5,6,10,11,12))
assert authored(sid)==original
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
assert call("configure_particles",save_id=sid)==settings
reopen,reopen_count=capture(sid,camera,"reopened")
assert reopen==expired and authored(sid)==original
assert path.read_bytes()==saved_bytes and opts.preset.read_bytes()==source and preset.read_bytes()==source
report={"control_count":control_count,"expired_count":expired_count,"reopen_count":reopen_count,
        "control_png":{f:hashlib.sha256(control[f]).hexdigest() for f in frames},
        "expired_png":{f:hashlib.sha256(expired[f]).hexdigest() for f in frames},
        "blank":{f:expired[f]==control[0] for f in frames}}
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_PARTICLE_LIFETIME",json.dumps(report,sort_keys=True),flush=True)
if opts.native_log:
    assert expired_count==reopen_count and expired_count[5]==expired_count[6]==40
    assert all(expired_count[f]==0 for f in (1,2,3,4,10,11,12)),expired_count
print("native particle lifetime disabled, still alive, explicit clear and reopen controls passed",flush=True)
assert all(expired[f]==control[0] for f in range(7,13)), "native simultaneous particle expiry leaves adjacent live particles"
if opts.native_log:
    assert all(expired_count[f]==0 for f in range(7,13)),expired_count
print("native simultaneous particle expiration removes every expired particle on the same step",flush=True)
