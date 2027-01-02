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
    rows=re.findall(r"NATIVE_PARTICLE_BOUNCE_STEP marker=(\d+) step=(\d+) count=(\d+) x=([-\d.e+]+) y=([-\d.e+]+) z=([-\d.e+]+) vx=([-\d.e+]+) vy=([-\d.e+]+) vz=([-\d.e+]+) mx=([-\d.e+]+) my=([-\d.e+]+)",text)
    assert rows,text[-4000:]
    return {int(row[1]):[int(row[2]),*map(float,row[3:])] for row in rows if row[0]==row[1] and int(row[1]) in frames}


def image_at(camera,frame,label):
    image=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
               renderer="standard",width=192,height=128,samples=2)
    png=base64.b64decode(image["content"][1]["data"],validate=True)
    assert png.startswith(bytes.fromhex("89504e470d0a1a0a"))
    assert struct.unpack(">II",png[16:24])==(192,128)
    (root/f"{label}-{frame}.png").write_bytes(png)
    return png


def capture(sid,camera,close,label,position):
    offset=trace_offset()
    images={}
    for frame in frames:
        state=call("set_playback",marker=frame,playing=False)
        assert state["timeline_marker"]==frame and state["timeline_repeat_mode"]=="off",state
        assert all(abs(x-y)<1e-5 for x,y in zip(call("get_timeline",save_id=sid)["world_pos"],position))
        time.sleep(.25)
        images[frame]=image_at(camera,frame,label)
        if frame==9:
            images["close"]=image_at(close,frame,label+"-close")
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


def setup(label,ground,bounce,reference=False):
    document=json.loads(source)
    particles=document["particles"]
    particles.update(destroy_at_amount=False,destroy_at_time=False,destroy_at_animation_finish=False,
                     bounding_box_type="ground" if ground else "none",bounding_box_ground_z=22,
                     destroy_at_bounding_box=0)
    assert len(particles["types"])==1
    document["resources"]=[{"id":"SHEETFIXTURE0001","type":"particle_sheet","filename":sheet.name}]
    particles["types"][0].update(temp_type="sheet",sprite_tex="SHEETFIXTURE0001",sprite_tex_image=0,
        sprite_frame_width=16,sprite_frame_height=16,sprite_frame_start=0,sprite_frame_end=0,
        alpha=.75,alpha_israndom=False,alpha_add=0,alpha_add_israndom=False,
        scale=.75,scale_israndom=False,scale_add=0,scale_add_israndom=False,
        angle_speed=0,angle_speed_israndom=0,angle_speed_add=0,angle_speed_add_israndom=0,
        sprite_angle=0,sprite_angle_israndom=False,sprite_angle_add=0,sprite_angle_add_israndom=False,
        sprite_animation_speed=60,sprite_animation_speed_israndom=False,sprite_animation_onend=0,
        spd_extend=True,spd=[0,0,0] if reference else [1200,-60,1200],spd_israndom=[0,0,0],
        spd_add=[0,0,0],spd_add_israndom=[0,0,0],spd_mul=[1,1,1],spd_mul_israndom=[0,0,0],
        bounding_box=True,bounce=bounce,bounce_factor=.5)
    preset=root/f"{label}.miparticles"
    preset.write_text(json.dumps(document),encoding="utf-8")
    call("project_action",action="new",name=label,folder=str(root/label))
    state=call("set_playback",marker=0,tempo=60,playing=False,repeat="off")
    assert state["project_tempo"]==60,state
    imported=call("import_asset_to_scene",path=str(preset))
    assert imported["ok"] and imported["created_count"]==1,imported
    sid=imported["created_timelines"][0]["save_id"]
    settings=call("configure_particles",save_id=sid,spawn_constant=False,spawn_amount=1,
            spawn_region_use=False,spawn_region_type="box",spawn_region_box_size=[40,40,0],
            destroy_at_amount=False,destroy_at_time=False)
    assert not settings["spawn_constant"] and settings["spawn_amount"]==1 and not settings["destroy_at_amount"] and not settings["destroy_at_time"],settings
    position=[99.9,99.9,23] if reference else [0,0,24]
    for frame,spawn,clear in ((0,False,False),(5,True,False),(6,False,False),(10,False,True)):
        call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":position[0],"POS_Y":position[1],"POS_Z":position[2],
            "SPAWN":spawn,"FREEZE":False,"CLEAR":clear,"CUSTOM_SEED":True,"SEED":5837})
    camera=call("create_object",type="camera",name="particle camera",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=camera,pos=[100,-250,24],target=[100,100,24])
    assert call("get_timeline",save_id=camera)["world_pos"]==[100,-250,24]
    close=call("create_object",type="camera",name="particle close",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=close,pos=[99.9,79.9,23],target=[99.9,99.9,23])
    assert all(abs(x-y)<1e-5 for x,y in zip(call("get_timeline",save_id=close)["world_pos"],[99.9,79.9,23]))
    call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False)
    original=authored(sid)
    assert [k["frame"] for k in original]==[0,5,6,10]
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
    assert not particles["destroy_at_animation_finish"] and not particles["destroy_at_bounding_box"],particles
    assert particles["bounding_box_type"]==("ground" if ground else "none") and particles["bounding_box_ground_z"]==22,particles
    assert ptype["temp_type"]=="sheet" and ptype["sprite_frame_width"]==16 and ptype["sprite_frame_height"]==16 and ptype["sprite_frame_start"]==0 and ptype["sprite_frame_end"]==0,ptype
    resource=next(r for r in doc["resources"] if r["id"]==ptype["sprite_tex"])
    assert resource["type"]=="particle_sheet" and (path.parent/resource["filename"]).read_bytes()==sheet_bytes,resource
    assert ptype["sprite_animation_speed"]==60 and not ptype["sprite_animation_speed_israndom"] and ptype["sprite_animation_onend"]==0,ptype
    assert ptype["spd"]==([0,0,0] if reference else [1200,-60,1200]) and ptype["bounce"]==bounce and ptype["bounce_factor"]==.5,ptype
    return sid,camera,close,original,path,saved_bytes,preset,position


def check_trace(trace,expected):
    if opts.native_log:
        for frame,want in expected.items():
            got=trace[frame]
            assert len(got)==len(want) and all(abs(x-y)<1e-5 for x,y in zip(got,want)),(frame,got,want)


report={}
for label,ground,bounce,reference in (("free",False,False,False),("ground",True,False,False),
                                    ("bounce",True,True,False),("reference",False,False,True)):
    sid,camera,close,original,path,saved_bytes,preset,position=setup(label,ground,bounce,reference)
    preset_bytes=preset.read_bytes()
    images,trace=capture(sid,camera,close,label,position)
    assert all(images[f]==images[0] for f in (1,2,3,4,10))
    assert all(images[f]!=images[0] for f in (5,6,7,8,9))
    if not reference:
        check_trace(trace,{5:[1,20,20,23,20,20,-1,1,1],6:[1,40,40,22,20,20,-1,1,1]})
    if label=="free":
        check_trace(trace,{f:[1,20*(f-4),20*(f-4),28-f,20,20,-1,1,1] for f in range(5,10)})
    elif label=="ground":
        check_trace(trace,{f:[1,20*(f-4),20*(f-4),max(22,28-f),20,20,-1,1,1] for f in range(5,10)})
    elif label=="reference":
        check_trace(trace,{f:[1,99.9,99.9,23,0,0,0,1,1] for f in range(5,10)})
    assert authored(sid)==original
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready()
    reopen,reopen_trace=capture(sid,camera,close,f"reopened-{label}",position)
    assert reopen==images and reopen_trace==trace and authored(sid)==original
    assert path.read_bytes()==saved_bytes and opts.preset.read_bytes()==source and preset.read_bytes()==preset_bytes and sheet.read_bytes()==sheet_bytes
    report[label]={"trace":trace,"png":{str(f):hashlib.sha256(images[f]).hexdigest() for f in images}}
assert all(report["free"]["png"][str(f)]==report["ground"]["png"][str(f)]==report["bounce"]["png"][str(f)] for f in range(7))
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_PARTICLE_BOUNCE",json.dumps(report,sort_keys=True),flush=True)
print("native particle symmetric no-ground and no-bounce controls, pre-contact PNGs, clear and reopen verified",flush=True)
check_trace(report["bounce"]["trace"],{7:[1,60,60,22,20,20,.5,.995,.995],
    8:[1,80,80,22.5,19.9,19.9,.5,.995,.995],
    9:[1,99.9,99.9,23,19.8005,19.8005,.5,.995,.995]})
assert report["bounce"]["png"]["close"]==report["reference"]["png"]["close"],"native ground bounce horizontal motion differs from symmetric reference pose"
print("native ground bounce preserves symmetric horizontal damping and expected rendered pose",flush=True)
