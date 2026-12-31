import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native cinematic shot workflow")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
args = parser.parse_args()
root = args.output_directory.resolve()
assert not root.exists() or not any(root.iterdir()), root
root.mkdir(parents=True, exist_ok=True)
url = f"http://127.0.0.1:{args.disposable_editor}/mcp"
width, height = 320, 180
rid = 0
trace = []
start_time = time.monotonic()


def call(name, /, *, raw=False, **params):
    global rid
    rid += 1
    began = time.monotonic()
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": params}}).encode()
    request = urllib.request.Request(url, body, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(request, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name, params, result)
    trace.append({"tool": name, "ms": round((time.monotonic()-began)*1000, 2)})
    return result if raw else json.loads(result["content"][0]["text"])


def decode(data):
    assert data.startswith(bytes.fromhex("89504e470d0a1a0a"))
    offset = 8
    payload = bytearray()
    while offset < len(data):
        n, kind = struct.unpack(">I4s", data[offset:offset+8])
        chunk = data[offset+8:offset+8+n]
        assert zlib.crc32(kind+chunk) & 0xffffffff == int.from_bytes(data[offset+8+n:offset+12+n],"big")
        offset += n+12
        if kind == b"IHDR":
            w,h,depth,color,compression,filtering,interlace=struct.unpack(">IIBBBBB",chunk)
            assert (w,h,depth,compression,filtering,interlace)==(width,height,8,0,0,0) and color in (2,6)
        elif kind==b"IDAT":
            payload.extend(chunk)
        elif kind==b"IEND":
            break
    c=4 if color==6 else 3
    stride=width*c
    raw=zlib.decompress(payload)
    assert len(raw)==height*(stride+1)
    prev=bytearray(stride)
    rgb=bytearray()
    for y in range(height):
        method=raw[y*(stride+1)]
        assert method<=4
        row=bytearray(raw[y*(stride+1)+1:(y+1)*(stride+1)])
        for x in range(stride):
            if method==0:
                break
            a=row[x-c] if x>=c else 0
            b=prev[x]
            d=prev[x-c] if x>=c else 0
            if method==1:
                value=a
            elif method==2:
                value=b
            elif method==3:
                value=(a+b)//2
            else:
                p=a+b-d
                pa,pb,pd=abs(p-a),abs(p-b),abs(p-d)
                value=a if pa<=pb and pa<=pd else b if pb<=pd else d
            row[x]=(row[x]+value)&255
        if c==4:
            assert all(x==255 for x in row[3::4]), ("nonopaque beauty",y)
            for x in range(0,stride,4):
                rgb.extend(row[x:x+3])
        else:
            rgb.extend(row)
        prev=row
    assert len(rgb)==width*height*3
    assert len(set(zip(rgb[::3],rgb[1::3],rgb[2::3])))>16, "constant or nearly constant beauty"
    return bytes(rgb)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def write_png(path,w,h,rows):
    def chunk(kind,data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
    path.write_bytes(bytes.fromhex("89504e470d0a1a0a")+chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,2,0,0,0))+
                     chunk(b"IDAT",zlib.compress(b"".join(b"\0"+row for row in rows)))+chunk(b"IEND",b""))


def preview(camera,frame,renderer,label):
    p={"camera_save_id":camera,"frame":frame,"renderer":renderer,"width":width,"height":height}
    if renderer=="realistic":
        p["samples"]=4
    raw=call("render_camera_frame",raw=True,**p)
    data=base64.b64decode(raw["content"][1]["data"],validate=True)
    path=root/(label+".png")
    path.write_bytes(data)
    return decode(data)


def delta(a,b):
    changed=[i//3 for i in range(0,len(a),3) if a[i:i+3]!=b[i:i+3]]
    assert changed, "volumetric control produced identical pixels"
    return {"pixels":len(changed),"bbox":[min(i%width for i in changed),min(i//width for i in changed),
                     max(i%width for i in changed)+1,max(i//width for i in changed)+1]}


def create(kind,name,values):
    return call("create_object",type=kind,name=name,values=values)["save_id"]


def keys(target,rows):
    for frame,values in rows:
        call("set_timeline_values",save_id=target,frame=frame,values=values)


def inspect(target):
    info=call("get_timeline",save_id=target)
    return {"values":info["values"],"keyframes":[{"frame":k["frame"],"values":k["values"],"curve":k["curve"]} for k in info["keyframes"]]}


def wait_terminal(job):
    deadline=time.monotonic()+240
    while time.monotonic()<deadline:
        status=call("get_export_status",job_id=job)
        if status["state"] not in ("starting","running"):
            return status
        time.sleep(.1)
    raise AssertionError(("sequence timeout",job))


assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="Signal chamber",folder=str(root/"project"))
call("set_playback",tempo=30,marker=0,playing=False)
call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#202536",
     sky_color="#142030",ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1)
floor=create("cube","graphite plinth",{"POS_Z":-6,"SCA_X":10,"SCA_Y":10,"SCA_Z":.25,"RGB_MUL":"#495368","ROUGHNESS":.68})
hero=create("cube","signal artifact",{"POS_Z":20,"SCA_X":2,"SCA_Y":2,"SCA_Z":2,"RGB_MUL":"#D8A16B","METALLIC":.35,"ROUGHNESS":.32})
base=create("cube","artifact pedestal",{"POS_Z":2,"SCA_X":2.5,"SCA_Y":2.5,"SCA_Z":.25,"RGB_MUL":"#313B50","ROUGHNESS":.64})
key=create("area_light","warm projected key",{"POS_X":0,"POS_Y":0,"POS_Z":80,"ROT_X":90,"ROT_Z":0,"LIGHT_RANGE":200,
    "LIGHT_STRENGTH":3,"LIGHT_VOLUME_STRENGTH":3,"LIGHT_COLOR":"#FFD29A","LIGHT_AREA_SIZE_X":80,"LIGHT_AREA_SIZE_Z":80})
call("set_area_light_shape",save_id=key,shape="disk")
rim=create("point_light","cool edge bounce",{"POS_X":50,"POS_Y":30,"POS_Z":35,"LIGHT_RANGE":110,"LIGHT_STRENGTH":1.2,
    "LIGHT_VOLUME_STRENGTH":.4,"LIGHT_COLOR":"#6F9FFF"})
volume=create("cube","light mist",{"POS_Z":20,"SCA_X":6,"SCA_Y":6,"SCA_Z":3,"FOG_VOLUME_ENABLED":True,
    "FOG_VOLUME_DENSITY":.08,"FOG_VOLUME_SCATTERING":1,"FOG_VOLUME_COLOR":"#FFFFFF"})
camera=create("camera","signal reveal",{"POS_X":-24,"POS_Y":-160,"POS_Z":20,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})
keys(camera,[(0,{"POS_X":-24,"POS_Y":-160,"CAM_FOV":45,"TRANSITION":"linear"}),
             (30,{"POS_X":0,"POS_Y":-145,"CAM_FOV":45,"TRANSITION":"linear"}),
             (60,{"POS_X":24,"POS_Y":-130,"CAM_FOV":45,"TRANSITION":"linear"})])
keys(hero,[(0,{"ROT_Z":0,"TRANSITION":"linear"}),(30,{"ROT_Z":20,"TRANSITION":"linear"}),(60,{"ROT_Z":40})])
keys(key,[(0,{"LIGHT_STRENGTH":2,"LIGHT_VOLUME_STRENGTH":1,"TRANSITION":"linear"}),
          (30,{"LIGHT_STRENGTH":3,"LIGHT_VOLUME_STRENGTH":3,"TRANSITION":"linear"}),
          (60,{"LIGHT_STRENGTH":3,"LIGHT_VOLUME_STRENGTH":3})])
for frame,name in ((0,"establish"),(30,"reveal"),(60,"hold")):
    call("timeline_markers",action="create",frame=frame,name=name)
call("select_timelines",save_ids=[hero])
framing=[]
for frame in (0,30,55):
    call("set_playback",marker=frame,playing=False)
    report=call("get_camera_framing",camera_save_id=camera,target_save_ids=[hero],width=width,height=height)
    target=report["targets"][0]
    assert target["status"]=="in_frame" and target["safe80"] and target["optical_depth"]>0,report
    framing.append(report)
call("set_playback",marker=30,playing=False)
controls={}
for renderer in ("standard","realistic"):
    on=preview(camera,30,renderer,renderer+"-fog-on")
    call("set_timeline_flags",save_id=volume,hide=True)
    off=preview(camera,30,renderer,renderer+"-fog-off")
    controls[renderer]={"fog":delta(on,off)}
    call("set_timeline_flags",save_id=volume,hide=False)
    assert preview(camera,30,renderer,renderer+"-fog-restored")==on
    call("set_light_output_keys",targets=[{"save_id":key,"frame":30,"volume_strength":0}])
    zero=preview(camera,30,renderer,renderer+"-volume-zero")
    controls[renderer]["light_volume"]=delta(on,zero)
    call("set_light_output_keys",targets=[{"save_id":key,"frame":30,"volume_strength":3}])
    assert preview(camera,30,renderer,renderer+"-volume-restored")==on
print("native volume controls",controls,flush=True)
for renderer in ("standard","realistic"):
    images=[preview(camera,f,renderer,f"{renderer}-frame-{f:02}") for f in (0,30,55)]
    assert len(set(map(digest,images)))==3,(renderer,"camera or hero animation did not change beauty")
call("set_playback",marker=30,playing=False)
authored={sid:inspect(sid) for sid in (camera,hero,key,volume)}
saved=call("project_action",action="save")
project=Path(saved["path"])
source=project.read_bytes()
call("project_action",action="open",path=str(project))
call("set_playback",marker=30,playing=False)
assert {sid:inspect(sid) for sid in authored}==authored
refs={f:preview(camera,f,"realistic",f"reference-{f:02}") for f in (0,30,55)}
for f,data in refs.items():
    assert data==decode((root/f"realistic-frame-{f:02}.png").read_bytes()),("reopen pixel mismatch",f)
preflight=call("render_preflight",camera_save_id=camera,start_frame=0,end_frame=60,output_path=str(root/"frames"))
assert preflight["ready"] and not preflight["blockers"] and preflight["missing_resources"]==0,preflight
before=call("get_app_state")
assert not before["project_changed"]
job=call("export_image_sequence",camera_save_id=camera,output_directory=str(root/"frames"),
         start_frame=0,end_frame=60,width=width,height=height,fps=6,renderer="realistic",samples=4,watermark=False)
assert job["started"] and job["total_frames"]==12,job
status=wait_terminal(job["job_id"])
assert status["state"]=="succeeded" and status["frames_done"]==status["total_frames"]==12,status
files=sorted((root/"frames").glob("frame_*.png"),key=lambda p:int(p.stem.split("_")[-1]))
assert len(files)==12 and [int(p.stem.split("_")[-1]) for p in files]==list(range(1,13))
images=[decode(p.read_bytes()) for p in files]
assert len(set(map(digest,images)))==12,"sequence contains repeated rendered frames"
rows=[]
for group in range(3):
    for y in range(height):
        rows.append(b"".join(images[group*4+i][y*width*3:(y+1)*width*3] for i in range(4)))
write_png(root/"contact-sheet.png",width*4,height*3,rows)
parity={str(f):refs[f]==images[f//5] for f in refs}
after=call("get_app_state")
for field in ("project_changed","timeline_marker","project_tempo","project_video_width","project_video_height"):
    assert after[field]==before[field],(field,before[field],after[field])
assert project.read_bytes()==source
report={"scene":"Signal chamber","silent":True,"width":width,"height":height,"fps":6,"frames":12,"samples":4,
        "elapsed_seconds":round(time.monotonic()-start_time,3),"preflight":preflight,"export":status,"framing":framing,
        "controls":controls,"preview_sequence_pixel_exact":parity,"sequence_pixel_sha256":[digest(p) for p in images],
        "roles":{"camera":camera,"hero":hero,"floor":floor,"pedestal":base,"key":key,"rim":rim,"volume":volume},"trace":trace}
(root/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
print("native signal chamber completed",json.dumps({"frames":12,"controls":controls,"preview_sequence_pixel_exact":parity,
      "seconds":report["elapsed_seconds"]}),flush=True)
assert all(parity.values()),("preview vs exported sequence pixels",parity)
