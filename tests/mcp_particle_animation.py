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
parser.add_argument("--template-frames",type=int,default=4)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
frames=tuple(range(17))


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
    rows=re.findall(r"NATIVE_PARTICLE_ANIM_STEP marker=(\d+) step=(\d+) count=(\d+) frame_min=(\d+) frame_max=(\d+) template_frames=(\d+)",text)
    assert rows, text[-4000:]
    return {int(step):[int(count),int(lo),int(hi),int(total)] for marker,step,count,lo,hi,total in rows if marker==step and int(step) in frames}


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


def setup(label,finish):
    document=json.loads(source)
    particles=document["particles"]
    particles.update(destroy_at_amount=False,destroy_at_time=False,destroy_at_animation_finish=finish,
                     bounding_box_type="none")
    assert len(particles["types"])==1
    particles["types"][0].update(alpha=.75,alpha_israndom=False,alpha_add=0,alpha_add_israndom=False,
        sprite_template_still_frame=False,sprite_template_random_frame=False,sprite_template_reverse=False,
        sprite_animation_speed=60,sprite_animation_speed_israndom=False,sprite_animation_onend=0)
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
    for frame,spawn,clear in ((0,False,False),(5,True,False),(6,False,False),(14,False,True),(16,False,False)):
        call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":0,"POS_Y":0,"POS_Z":24,
            "SPAWN":spawn,"FREEZE":False,"CLEAR":clear,"CUSTOM_SEED":True,"SEED":5837})
    camera=call("create_object",type="camera",name="particle camera",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,0,24])
    assert call("get_timeline",save_id=camera)["world_pos"]==[0,-100,24]
    call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False)
    original=authored(sid)
    assert [k["frame"] for k in original]==[0,5,6,14,16]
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
    assert particles["destroy_at_animation_finish"]==finish,particles
    assert ptype["temp_type"]=="template" and ptype["sprite_template"]=="splash" and not ptype["sprite_template_still_frame"] and not ptype["sprite_template_random_frame"],ptype
    assert ptype["sprite_animation_speed"]==60 and not ptype["sprite_animation_speed_israndom"] and ptype["sprite_animation_onend"]==0,ptype
    return sid,camera,original,path,saved_bytes,preset


sid,camera,original,path,saved_bytes,preset=setup("control",False)
control,control_trace=capture(sid,camera,"control")
assert all(control[f]==control[0] for f in (1,2,3,4,14,15,16))
assert control[5]!=control[0], "native template initial frame absent"
total=opts.template_frames
if opts.native_log:
    native_total=control_trace[5][3]
    assert total is None or native_total==total,(native_total,total)
    total=native_total
    assert 2<=total<=8,total
    assert all(control_trace[f]==[40,min(f-5,total-1),min(f-5,total-1),total] for f in range(5,14)),control_trace
    assert all(control_trace[f]==[0,0,0,0] for f in (1,2,3,4,14,15,16)),control_trace
assert total is not None and 2<=total<=8
terminal=5+total-1
assert control[terminal-1]!=control[0],"native template pre-terminal frame absent"
sid,camera,original,path,saved_bytes,preset=setup("finish",True)
preset_bytes=preset.read_bytes()
finish,finish_trace=capture(sid,camera,"finish")
assert all(finish[f]==control[f] for f in (*range(terminal),14,15,16))
assert authored(sid)==original
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
reopen,reopen_trace=capture(sid,camera,"reopened")
assert reopen==finish and authored(sid)==original
assert path.read_bytes()==saved_bytes and opts.preset.read_bytes()==source and preset.read_bytes()==preset_bytes
report={"template_frames":total,"terminal":terminal,"control_trace":control_trace,
        "finish_trace":finish_trace,"reopen_trace":reopen_trace,
        "control_png":{f:hashlib.sha256(control[f]).hexdigest() for f in frames},
        "finish_png":{f:hashlib.sha256(finish[f]).hexdigest() for f in frames},
        "blank":{f:finish[f]==control[0] for f in frames}}
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_PARTICLE_ANIM",json.dumps(report,sort_keys=True),flush=True)
if opts.native_log:
    assert finish_trace==reopen_trace
    assert all(finish_trace[f]==control_trace[f] for f in range(1,terminal)),finish_trace
    assert all(finish_trace[f]==[0,0,0,0] for f in (14,15,16)),finish_trace
print("native particle template animation disabled finish, pre-terminal, explicit clear and reopen verified",flush=True)
if opts.native_log:
    assert all(finish_trace[f]==[0,0,0,0] for f in range(terminal,17)), "native simultaneous template animation completion leaves adjacent live particles"
assert all(finish[f]==control[0] for f in range(terminal,17)), "native simultaneous template animation completion leaves visible particles"
print("native simultaneous particle template animation completion clears every finished particle",flush=True)
