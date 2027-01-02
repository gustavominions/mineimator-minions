import argparse
import base64
import hashlib
import json
import re
from pathlib import Path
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
    rows=re.findall(r"NATIVE_PARTICLE_COLLISION_STEP marker=(\d+) step=(\d+) count=(\d+) z_min=([\d.e+-]+) z_max=([\d.e+-]+)",text)
    assert rows, text[-4000:]
    return {int(step):[int(count),float(lo),float(hi)] for marker,step,count,lo,hi in rows if marker==step and int(step) in frames}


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


def setup(label,ground):
    document=json.loads(source)
    particles=document["particles"]
    particles.update(destroy_at_amount=False,destroy_at_time=False,destroy_at_animation_finish=False,
                     bounding_box_type="ground" if ground else "none",bounding_box_ground_z=22,
                     destroy_at_bounding_box=1)
    assert len(particles["types"])==1
    particles["types"][0].update(alpha=.75,alpha_israndom=False,alpha_add=0,alpha_add_israndom=False,
        spd_extend=True,spd=[-60,-60,-60],spd_israndom=[0,0,0],spd_add=[0,0,0],spd_add_israndom=[0,0,0],
        spd_mul=[1,1,1],spd_mul_israndom=[0,0,0],angle_speed=0,angle_speed_israndom=0,
        angle_speed_add=0,angle_speed_add_israndom=0,bounce=False,bounding_box=True)
    preset=root/f"{label}.miparticles"
    preset.write_text(json.dumps(document),encoding="utf-8")
    call("project_action",action="new",name=label,folder=str(root/label))
    state=call("set_playback",marker=0,tempo=60,playing=False,repeat="off")
    assert state["project_tempo"]==60,state
    imported=call("import_asset_to_scene",path=str(preset))
    assert imported["ok"] and imported["created_count"]==1,imported
    sid=imported["created_timelines"][0]["save_id"]
    settings=call("configure_particles",save_id=sid,spawn_constant=False,spawn_amount=40,
            spawn_region_use=True,spawn_region_type="box",spawn_region_box_size=[40,40,0],
            destroy_at_amount=False,destroy_at_time=False)
    assert not settings["spawn_constant"] and settings["spawn_amount"]==40 and not settings["destroy_at_amount"] and not settings["destroy_at_time"],settings
    for frame,spawn,clear in ((0,False,False),(5,True,False),(6,False,False),(10,False,True),(12,False,False)):
        call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":0,"POS_Y":0,"POS_Z":24,
            "SPAWN":spawn,"FREEZE":False,"CLEAR":clear,"CUSTOM_SEED":True,"SEED":5837})
    camera=call("create_object",type="camera",name="particle camera",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,0,24])
    assert call("get_timeline",save_id=camera)["world_pos"]==[0,-100,24]
    call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False)
    original=authored(sid)
    assert [k["frame"] for k in original]==[0,5,6,10,12]
    saved=call("project_action",action="save")
    assert saved["saved"]
    path=Path(saved["path"])
    saved_bytes=path.read_bytes()
    doc=json.loads(saved_bytes)
    timeline=next(t for t in doc["timelines"] if t["id"]==sid)
    particles=next(t for t in doc["templates"] if t["id"]==timeline["temp"])["particles"]
    assert not particles["destroy_at_time"] and not particles["destroy_at_amount"],particles
    ptype=particles["types"][0]
    assert ptype["alpha"]==.75 and ptype["alpha_add"]==0 and not ptype["alpha_israndom"] and not ptype["alpha_add_israndom"],ptype
    assert particles["bounding_box_type"]==("ground" if ground else "none") and particles["bounding_box_ground_z"]==22 and particles["destroy_at_bounding_box"],particles
    assert ptype["spd"]==[-60,-60,-60] and not any(ptype["spd_israndom"]) and ptype["bounding_box"] and not ptype["bounce"],ptype
    return sid,camera,original,path,saved_bytes,preset


sid,camera,original,path,saved_bytes,preset=setup("control",False)
control,control_trace=capture(sid,camera,"control")
assert all(control[f]==control[0] for f in (1,2,3,4,10,11,12))
assert all(control[f]!=control[0] for f in (5,6,7,8,9))
if opts.native_log:
    assert all(control_trace[f]==[40,28-f,28-f] for f in range(5,10)),control_trace
    assert all(control_trace[f]==[0,0,0] for f in (1,2,3,4,10,11,12)),control_trace
sid,camera,original,path,saved_bytes,preset=setup("ground",True)
preset_bytes=preset.read_bytes()
ground,ground_trace=capture(sid,camera,"ground")
assert all(ground[f]==control[f] for f in (0,1,2,3,4,5,6,10,11,12))
assert authored(sid)==original
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
reopen,reopen_trace=capture(sid,camera,"reopened")
assert reopen==ground and authored(sid)==original
assert path.read_bytes()==saved_bytes and opts.preset.read_bytes()==source and preset.read_bytes()==preset_bytes
report={"control_trace":control_trace,"ground_trace":ground_trace,"reopen_trace":reopen_trace,
        "control_png":{f:hashlib.sha256(control[f]).hexdigest() for f in frames},
        "ground_png":{f:hashlib.sha256(ground[f]).hexdigest() for f in frames},
        "blank":{f:ground[f]==control[0] for f in frames}}
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_PARTICLE_COLLISION",json.dumps(report,sort_keys=True),flush=True)
if opts.native_log:
    assert ground_trace==reopen_trace and ground_trace[5]==[40,23,23] and ground_trace[6]==[40,22,22],ground_trace
    assert all(ground_trace[f]==[0,0,0] for f in (1,2,3,4,10,11,12)),ground_trace
print("native particle ground boundary, no-collision control, explicit clear and reopen verified",flush=True)
if opts.native_log:
    assert all(ground_trace[f]==[0,0,0] for f in range(7,13)), "native simultaneous ground collision leaves adjacent live particles"
assert all(ground[f]==control[0] for f in range(7,13)), "native simultaneous ground collision leaves visible particles"
print("native simultaneous ground collision removes every colliding particle on same step",flush=True)
