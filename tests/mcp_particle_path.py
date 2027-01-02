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
    rows=re.findall(r"NATIVE_PARTICLE_PATH_STEP marker=(\d+) step=(\d+) count=(\d+) x=([-\d.e+]+) y=([-\d.e+]+) z=([-\d.e+]+) vx=([-\d.e+]+) vy=([-\d.e+]+) vz=([-\d.e+]+) mx=([-\d.e+]+) my=([-\d.e+]+) ax=([-\d.e+]+) ay=([-\d.e+]+) az=([-\d.e+]+) aspeed=([-\d.e+]+)",text)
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


def setup(label,box,destroy,velocity,enabled):
    document=json.loads(source)
    particles=document["particles"]
    particles.update(destroy_at_amount=False,destroy_at_time=False,destroy_at_animation_finish=False,
                     bounding_box_type="spawn" if box else "none",destroy_at_bounding_box=destroy)
    assert len(particles["types"])==1
    document["resources"]=[{"id":"SHEETFIXTURE0001","type":"particle_sheet","filename":sheet.name}]
    particles["types"][0].update(temp_type="sheet",sprite_tex="SHEETFIXTURE0001",sprite_tex_image=0,
        sprite_frame_width=16,sprite_frame_height=16,sprite_frame_start=0,sprite_frame_end=0,
        alpha=.75,alpha_israndom=False,alpha_add=0,alpha_add_israndom=False,
        scale=.75,scale_israndom=False,scale_add=0,scale_add_israndom=False,
        angle_extend=True,angle=[180,0,0],angle_israndom=[0,0,0],angle_speed=0,angle_speed_israndom=0,angle_speed_add=0,angle_speed_add_israndom=0,
        sprite_angle=0,sprite_angle_israndom=False,sprite_angle_add=0,sprite_angle_add_israndom=False,
        sprite_animation_speed=60,sprite_animation_speed_israndom=False,sprite_animation_onend=0,
        spd_extend=True,spd=[0,velocity,0],spd_israndom=[0,0,0],
        spd_add=[0,0,0],spd_add_israndom=[0,0,0],spd_mul=[1,1,1],spd_mul_israndom=[0,0,0],
        spawn_region=False,bounding_box=enabled,bounce=False,bounce_factor=.5)
    preset=root/f"{label}.miparticles"
    preset.write_text(json.dumps(document),encoding="utf-8")
    call("project_action",action="new",name=label,folder=str(root/label))
    state=call("set_playback",marker=0,tempo=60,playing=False,repeat="off")
    assert state["project_tempo"]==60,state
    path_id=call("create_object",type="path",name="tube path")["save_id"]
    kids=[t["save_id"] for t in call("list_timelines")["timelines"] if t.get("parent_save_id")==path_id]
    points=[call("get_timeline",save_id=k)["world_pos"] for k in kids]
    print("native path points",label,points,flush=True)
    assert sorted(points)==[[-32,-32,0],[-32,32,0],[32,-32,0],[32,32,0]],points
    for k,x in zip(kids,(-48,-16,16,48)):
        call("set_timeline_values",save_id=k,frame=0,values={"POS_X":x,"POS_Y":0,"POS_Z":0})
    call("set_playback",marker=0,playing=False)
    points=[call("get_timeline",save_id=k)["world_pos"] for k in kids]
    print("native collinear path points",label,points,flush=True)
    assert points==[[-48,0,0],[-16,0,0],[16,0,0],[48,0,0]],points
    path_scene=Path(call("project_action",action="save")["path"])
    path_doc=json.loads(path_scene.read_bytes())
    path_row=next(t for t in path_doc["timelines"] if t["id"]==path_id)
    assert path_row["path"]["closed"] and path_row["path"]["smooth"],path_row
    path_row["path"].update(closed=False,smooth=False)
    path_scene.write_text(json.dumps(path_doc),encoding="utf-8")
    assert call("project_action",action="open",path=str(path_scene))["loaded"]
    ready()
    assert [call("get_timeline",save_id=k)["world_pos"] for k in kids]==points
    position=[0,0,0]
    imported=call("import_asset_to_scene",path=str(preset))
    assert imported["ok"] and imported["created_count"]==1,imported
    sid=imported["created_timelines"][0]["save_id"]
    settings=call("configure_particles",save_id=sid,spawn_constant=False,spawn_amount=1,
            spawn_region_use=True,spawn_region_type="path",spawn_region_path_save_id=path_id,spawn_region_path_radius=10,
            destroy_at_amount=False,destroy_at_time=False)
    assert settings["spawn_region_path_save_id"]==path_id and settings["spawn_region_path_radius"]==10 and settings["spawn_region_type"]=="path" and settings["spawn_region_use"],settings
    for frame,spawn,clear in ((0,False,False),(5,True,False),(6,False,False),(10,False,True)):
        call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":position[0],"POS_Y":position[1],"POS_Z":position[2],
            "SPAWN":spawn,"FREEZE":False,"CLEAR":clear,"CUSTOM_SEED":True,"SEED":5837})
    camera=call("create_object",type="camera",name="particle camera",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-200,10],target=[0,0,10])
    close=call("create_object",type="camera",name="particle close",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=close,pos=[0,-20,10],target=[0,0,10])
    call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False)
    original=authored(sid)
    assert [k["frame"] for k in original]==[0,5,6,10],original
    saved=call("project_action",action="save")
    assert saved["saved"]
    path=Path(saved["path"])
    saved_bytes=path.read_bytes()
    doc=json.loads(saved_bytes)
    path_row=next(t for t in doc["timelines"] if t["id"]==path_id)
    assert not path_row["path"]["closed"] and not path_row["path"]["smooth"],path_row
    timeline=next(t for t in doc["timelines"] if t["id"]==sid)
    particles=next(t for t in doc["templates"] if t["id"]==timeline["temp"])["particles"]
    assert particles["bounding_box_type"]==("spawn" if box else "none") and bool(particles["destroy_at_bounding_box"])==destroy,particles
    assert particles["spawn_region_type"]=="path" and particles["spawn_region_path"]==path_id and particles["spawn_region_path_radius"]==10 and particles["spawn_region_use"],particles
    assert not particles["destroy_at_time"] and not particles["destroy_at_amount"] and not particles["destroy_at_animation_finish"],particles
    ptype=particles["types"][0]
    assert not ptype["spawn_region"] and bool(ptype["bounding_box"])==enabled and not ptype["bounce"] and ptype["spd"]==[0,velocity,0],ptype
    assert ptype["alpha"]==.75 and ptype["alpha_add"]==0 and ptype["scale"]==.75 and ptype["scale_add"]==0,ptype
    resource=next(r for r in doc["resources"] if r["id"]==ptype["sprite_tex"])
    assert resource["type"]=="particle_sheet" and (path.parent/resource["filename"]).read_bytes()==sheet_bytes,resource
    return sid,camera,close,original,path,saved_bytes,preset,position,path_id,points


def check_trace(trace,expected):
    if opts.native_log:
        for frame,want in expected.items():
            got=trace[frame]
            assert len(got)>=len(want) and all(abs(x-y)<1e-5 for x,y in zip(got,want)),(frame,got,want)


cases=(
    ("free",False,True,240,True),
    ("unbounded-type",True,True,240,False),
    ("no-destroy",True,False,240,True),
    ("stationary",True,True,0,True),
    ("destroy",True,True,240,True),
)
report={}
for case in cases:
    label=case[0]
    sid,camera,close,original,path,saved_bytes,preset,position,path_id,points=setup(*case)
    preset_bytes=preset.read_bytes()
    images,trace=capture(sid,camera,close,label,position)
    assert all(images[f]==images[0] for f in (1,2,3,4,10))
    assert all(images[f]!=images[0] for f in (5,6))
    check_trace(trace,{f:[0] for f in (1,2,3,4,10)})
    if label=="stationary":
        check_trace(trace,{f:[1,0,0,0,0,0,0] for f in range(5,10)})
    else:
        check_trace(trace,{5:[1,0,0,4,0,0,4],6:[1,0,0,8,0,0,4]})
    if label in ("free","unbounded-type"):
        check_trace(trace,{f:[1,0,0,4*(f-4),0,0,4] for f in range(5,10)})
    elif label=="no-destroy":
        check_trace(trace,{f:[1,0,0,10,0,0,4] for f in (7,8,9)})
    if label!="destroy":
        assert all(images[f]!=images[0] for f in range(5,10))
    assert authored(sid)==original
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready()
    assert call("configure_particles",save_id=sid)["spawn_region_path_save_id"]==path_id
    kids=[t["save_id"] for t in call("list_timelines")["timelines"] if t.get("parent_save_id")==path_id]
    assert sorted(call("get_timeline",save_id=k)["world_pos"] for k in kids)==sorted(points)
    reopen,reopen_trace=capture(sid,camera,close,f"reopened-{label}",position)
    assert reopen==images and reopen_trace==trace and authored(sid)==original
    assert path.read_bytes()==saved_bytes and opts.preset.read_bytes()==source and preset.read_bytes()==preset_bytes and sheet.read_bytes()==sheet_bytes
    report[label]={"trace":trace,"png":{str(f):hashlib.sha256(images[f]).hexdigest() for f in images}}
assert report["free"]==report["unbounded-type"]
assert all(report["free"]["png"][str(f)]==report["no-destroy"]["png"][str(f)]==report["destroy"]["png"][str(f)] for f in range(7))
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_PARTICLE_PATH",json.dumps(report,sort_keys=True),flush=True)
print("native path collision controls no contact, disabled destroy, disabled boundary, pre-contact, clear and reopen verified",flush=True)
check_trace(report["destroy"]["trace"],{f:[0] for f in (7,8,9)})
assert all(report["destroy"]["png"][str(f)]==report["destroy"]["png"]["0"] for f in (7,8,9)),"native path contact did not destroy rendered particle"
print("native path boundary destroys particle at first strict over-radius contact",flush=True)
