import argparse
import base64
import hashlib
import json
import re
from pathlib import Path
import struct
import time
import urllib.request
import zlib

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
frames=tuple(range(11))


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
    rows=re.findall(r"NATIVE_PARTICLE_STILL_STEP marker=(\d+) step=(\d+) count=(\d+) frame_min=(\d+) frame_max=(\d+) sheet_frames=(\d+)",text)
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


def make_sheet(path):
    colors=((255,40,40,255),(40,255,40,255),(40,40,255,255),(255,220,40,255))
    pixels=b"".join(b"\x00"+b"".join(bytes(colors[(y//16)*2+x//16]) for x in range(32)) for y in range(32))
    def chunk(name,data):
        return struct.pack(">I",len(data))+name+data+struct.pack(">I",zlib.crc32(name+data)&0xffffffff)
    path.write_bytes(bytes.fromhex("89504e470d0a1a0a")+chunk(b"IHDR",struct.pack(">IIBBBBB",32,32,8,6,0,0,0))+
                     chunk(b"IDAT",zlib.compress(pixels))+chunk(b"IEND",b""))


sheet=root/"particle-sheet.png"
make_sheet(sheet)
sheet_bytes=sheet.read_bytes()


def setup(label,finish,index):
    document=json.loads(source)
    particles=document["particles"]
    particles.update(destroy_at_amount=False,destroy_at_time=False,destroy_at_animation_finish=finish,
                     bounding_box_type="none")
    assert len(particles["types"])==1
    document["resources"]=[{"id":"SHEETFIXTURE0001","type":"particle_sheet","filename":sheet.name}]
    particles["types"][0].update(temp_type="sheet",sprite_tex="SHEETFIXTURE0001",sprite_tex_image=0,
        sprite_frame_width=16,sprite_frame_height=16,sprite_frame_start=index,sprite_frame_end=index,
        alpha=.75,alpha_israndom=False,alpha_add=0,alpha_add_israndom=False,
        scale=1,scale_israndom=False,scale_add=0,scale_add_israndom=False,
        angle_speed=0,angle_speed_israndom=0,angle_speed_add=0,angle_speed_add_israndom=0,
        sprite_angle=0,sprite_angle_israndom=False,sprite_angle_add=0,sprite_angle_add_israndom=False,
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
    for frame,spawn,clear in ((0,False,False),(5,True,False),(6,False,False),(8,False,True),(10,False,False)):
        call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":0,"POS_Y":0,"POS_Z":24,
            "SPAWN":spawn,"FREEZE":False,"CLEAR":clear,"CUSTOM_SEED":True,"SEED":5837})
    camera=call("create_object",type="camera",name="particle camera",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,0,24])
    assert call("get_timeline",save_id=camera)["world_pos"]==[0,-100,24]
    call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False)
    original=authored(sid)
    assert [k["frame"] for k in original]==[0,5,6,8,10]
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
    assert ptype["temp_type"]=="sheet" and ptype["sprite_frame_width"]==16 and ptype["sprite_frame_height"]==16 and ptype["sprite_frame_start"]==index and ptype["sprite_frame_end"]==index,ptype
    resource=next(r for r in doc["resources"] if r["id"]==ptype["sprite_tex"])
    assert resource["type"]=="particle_sheet" and (path.parent/resource["filename"]).read_bytes()==sheet_bytes,resource
    assert ptype["sprite_animation_speed"]==60 and not ptype["sprite_animation_speed_israndom"] and ptype["sprite_animation_onend"]==0,ptype
    return sid,camera,original,path,saved_bytes,preset


report={}
controls=[]
for index in range(4):
    sid,camera,original,path,saved_bytes,preset=setup(f"control-{index}",False,index)
    control,control_trace=capture(sid,camera,f"control-{index}")
    assert all(control[f]==control[0] for f in (1,2,3,4,8,9,10))
    assert control[5]!=control[0] and control[5]==control[6]==control[7]
    controls.append(control[5])
    if opts.native_log:
        assert all(control_trace[f]==[40,index,index,1] for f in (5,6,7)),control_trace
        assert all(control_trace[f]==[0,0,0,0] for f in (1,2,3,4,8,9,10)),control_trace
    sid,camera,original,path,saved_bytes,preset=setup(f"finish-{index}",True,index)
    preset_bytes=preset.read_bytes()
    finish,finish_trace=capture(sid,camera,f"finish-{index}")
    assert all(finish[f]==control[0] for f in (0,1,2,3,4,8,9,10))
    assert authored(sid)==original
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready()
    reopen,reopen_trace=capture(sid,camera,f"reopened-{index}")
    assert reopen==finish and authored(sid)==original
    assert path.read_bytes()==saved_bytes and opts.preset.read_bytes()==source and preset.read_bytes()==preset_bytes and sheet.read_bytes()==sheet_bytes
    if opts.native_log:
        assert finish_trace==reopen_trace
        assert all(finish_trace[f]==[0,0,0,0] for f in (1,2,3,4,8,9,10)),finish_trace
    report[index]={"control_trace":control_trace,"finish_trace":finish_trace,"reopen_trace":reopen_trace,
        "control_png":{f:hashlib.sha256(control[f]).hexdigest() for f in frames},
        "finish_png":{f:hashlib.sha256(finish[f]).hexdigest() for f in frames},
        "matching":{f:finish[f]==control[f] for f in frames}}
assert len(set(controls))==4,"real fixed sheet indices are not visually distinct"
for index in (0,2,3):
    assert all(report[index]["matching"].values()),report
    if opts.native_log:
        assert report[index]["control_trace"]==report[index]["finish_trace"],report
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_PARTICLE_STILL",json.dumps(report,sort_keys=True),flush=True)
print("native particle fixed sheet four distinct controls, indices0/2/3 finish, explicit clear and reopen verified",flush=True)
if opts.native_log:
    assert report[1]["control_trace"]==report[1]["finish_trace"],"native fixed sheet index1 wrongly completes animation"
assert all(report[1]["matching"].values()),"native fixed sheet index1 disappears when finish enabled"
print("native fixed sheet all atlas indices preserve their still particle when finish enabled",flush=True)
