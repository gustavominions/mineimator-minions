import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser=argparse.ArgumentParser(description="native volumetric shadow capability")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
width,height=256,144
rid=0


def call(name,/,*,raw=False,**args):
    global rid
    rid+=1
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        reply=json.load(response)
    assert reply.get("id")==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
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
            rgb.extend(row)
        else:
            for x in range(0,stride,3):
                rgb.extend(row[x:x+3]+b"\xff")
        prev=row
    assert len(rgb)==width*height*4
    return bytes(rgb)





def create(kind,name,values):
    return call("create_object",type=kind,name=name,values=values)["save_id"]

def xyz(v):
    return dict(zip(("POS_X","POS_Y","POS_Z"),v))

def cube(name,pos,scale,extra):
    sid=create("cube",name,xyz(pos)|dict(zip(("SCA_X","SCA_Y","SCA_Z"),scale))|extra)
    pivot=call("set_rotation_pivot",save_id=sid,position=[0,0,0],enabled=True)
    assert pivot["enabled"] and pivot["effective_position"]==[0,0,0]
    assert call("get_timeline",save_id=sid)["world_pos"]==pos
    return sid

def key(sid,**values):
    call("set_timeline_values",save_id=sid,frame=0,values=values)

def shadows(enabled):
    call("set_light_shadows",targets=[{"save_id":light,"shadows":enabled}])
    assert call("get_timeline",save_id=light)["casts_shadows"]==enabled

def hidden(sid,hidden):
    call("set_timeline_flags",save_id=sid,hide=hidden)

def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        app=call("get_app_state")
        if app["assets_ready"] and app["render_queue"]["editor_idle"] and not app["window_state"] and not app["placing"]:
            return app
        time.sleep(.1)
    raise AssertionError("editor not ready")

def pose():
    call("set_playback",marker=0,tempo=30,playing=False)
    call("select_timelines",save_ids=[])

def framing():
    data=call("get_camera_framing",camera_save_id=camera,target_save_ids=[subject,blocker],width=width,height=height)
    assert data["projection"]=="unshaken_perspective"
    out={}
    for label,sid in (("target",subject),("blocker",blocker)):
        row=next(row for row in data["targets"] if row["save_id"]==sid)
        assert row["status"]=="in_frame",row
        x,y=[int(a*n) for a,n in zip(row["uv"],(width,height))]
        out[label]=(x-2,y-2,x+3,y+3)
    a,b=out.values()
    assert a[2]<=b[0] or b[2]<=a[0] or a[3]<=b[1] or b[3]<=a[1]
    return out

def crop(rgba,box):
    return [rgba[(y*width+x)*4:(y*width+x+1)*4] for y in range(box[1],box[3]) for x in range(box[0],box[2])]

def meter(pixels):
    assert len(pixels)==25 and all(p[3]==255 for p in pixels)
    luma=[(2126*r+7152*g+722*b+5000)//10000 for r,g,b,a in pixels]
    return {"luma":sum(luma)/len(luma),"channel_clipped":sum(any(c==255 for c in p[:3]) for p in pixels)}

def state():
    return ready(),{sid:call("get_timeline",save_id=sid) for sid in ids},project.read_bytes()

def capture(label):
    pose()
    before=state()
    assert framing()==regions
    frames={}
    for mode in ("standard","realistic"):
        args=dict(camera_save_id=camera,renderer=mode,frame=0,width=width,height=height)
        if mode=="realistic":
            args["samples"]=4
        pass_data={}
        for layer in ("combined","depth"):
            def render():
                result=call("render_camera_frame",raw=True,**args,render_pass=layer)
                meta=json.loads(result["content"][0]["text"])
                assert meta["camera_save_id"]==camera and meta["frame"]==0 and (meta["width"],meta["height"])==(width,height)
                if layer!="combined":
                    assert meta["render_pass"]==layer
                return base64.b64decode(result["content"][1]["data"],validate=True)
            png=render()
            assert render()==png,("nondeterministic pass",label,mode,layer)
            (root/(label+"-"+mode+"-"+layer+".png")).write_bytes(png)
            rgba=decode(png)
            pass_data[layer]=(png,{name:crop(rgba,box) for name,box in regions.items()})
        log={"beauty":{name:meter(pixels) for name,pixels in pass_data["combined"][1].items()},
             "roi_depth":{name:hashlib.sha256(b"".join(pixels)).hexdigest() for name,pixels in pass_data["depth"][1].items()},
             "hashes":{layer:hashlib.sha256(data[0]).hexdigest() for layer,data in pass_data.items()}}
        print("native volume shadow sample",label,mode,json.dumps(log,sort_keys=True),flush=True)
        frames[mode]=pass_data
    assert state()==before,("read-only mutation",label)
    return frames

def equivalent(a,b):
    return all(a[m][p][0]==b[m][p][0] for m in a for p in a[m])

ready()
call("project_action",action="new",name="volume-shadow-probe",folder=str(root/"scene"))
call("set_environment",sunlight_strength=0,sunlight_volume_strength=0,sunlight_color="#000000",
     ambient_color="#000000",sky_color="#101010",ground_show=False,sky_clouds_show=False,
     fog_show=False,sky_time=45,twilight=False,wind=False,brightness=1)
call("set_color_grading",gamma=2.2)
camera=create("camera","fixed camera",{"CAM_FOV":45})
call("camera_look_at",save_id=camera,frame=0,pos=[0,-100,20],target=[0,0,20])
subject=cube("receiver then local fog",[0,0,20],[.5,.5,.5],
    {"RGB_MUL":"#808080","ROUGHNESS":1,"FOG_VOLUME_ENABLED":False,"FOG_VOLUME_DENSITY":.12,
     "FOG_VOLUME_SCATTERING":1,"FOG_VOLUME_ABSORPTION":0,"FOG_VOLUME_COLOR":"#FFFFFF",
     "FOG_VOLUME_EXTINCTION_COLOR":"#FFFFFF","WIND_INFLUENCE":0})
blocker=cube("off camera ray shadow blocker",[-23,-20,20],[.9,.9,.9],{"RGB_MUL":"#505050","ROUGHNESS":1})
light=create("point_light","side light",xyz([-45,-40,20])|
    {"LIGHT_RANGE":180,"LIGHT_SIZE":0,"LIGHT_STRENGTH":3,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFFFFF"})
ids=[camera,subject,blocker,light]
pose()
regions=framing()
print("native volume shadow regions",json.dumps(regions,sort_keys=True),flush=True)
saved=call("project_action",action="save")
assert saved["saved"]
project=Path(saved["path"])
shadows(False)
surface_clear=capture("surface-no-shadow")
shadows(True)
surface_shadow=capture("surface-shadow")
hidden(blocker,True)
surface_unblocked=capture("surface-unblocked")
hidden(blocker,False)
assert equivalent(capture("surface-shadow-restored"),surface_shadow)
for mode in surface_clear:
    def data(frame,layer,region="target"):
        return frame[mode][layer][1][region]
    assert data(surface_shadow,"depth")==data(surface_unblocked,"depth")==data(surface_clear,"depth"),("blocker entered view ray",mode)
    assert data(surface_shadow,"depth","blocker")!=data(surface_unblocked,"depth","blocker"),("blocker geometry did not change",mode)
    assert data(surface_shadow,"combined")!=data(surface_clear,"combined"),("direct shadow control missing",mode)
    assert data(surface_unblocked,"combined")==data(surface_clear,"combined"),("direct shadow removal did not recover",mode)
    assert meter(data(surface_clear,"combined"))["luma"]>meter(data(surface_shadow,"combined"))["luma"],("direct shadow did not darken receiver",mode)
print("native direct shadow positive and independent camera-depth control",flush=True)

key(subject,FOG_VOLUME_ENABLED=True)
assert call("get_timeline",save_id=subject)["values"]["FOG_VOLUME_ENABLED"]
key(light,LIGHT_VOLUME_STRENGTH=1)
shadows(False)
fog_clear=capture("fog-no-shadow")
shadows(True)
fog_shadow=capture("fog-shadow")
hidden(blocker,True)
fog_unblocked=capture("fog-unblocked")
hidden(blocker,False)
assert equivalent(capture("fog-shadow-restored"),fog_shadow)
key(light,LIGHT_VOLUME_STRENGTH=0)
fog_dark=capture("fog-dark")
key(light,LIGHT_VOLUME_STRENGTH=1)
assert equivalent(capture("fog-light-restored"),fog_shadow)
assert call("project_action",action="save")["saved"]
assert call("project_action",action="open",path=str(project))["loaded"]
assert equivalent(capture("fog-reopened"),fog_shadow)
metrics={}
for mode in surface_clear:
    def data(frame,layer,region="target"):
        return frame[mode][layer][1][region]
    assert data(fog_shadow,"depth")==data(fog_unblocked,"depth")==data(fog_clear,"depth")==data(fog_dark,"depth")
    assert data(fog_shadow,"depth","blocker")!=data(fog_unblocked,"depth","blocker")
    shadow_gain=meter(data(surface_clear,"combined"))["luma"]-meter(data(surface_shadow,"combined"))["luma"]
    fog_gain=meter(data(fog_clear,"combined"))["luma"]-meter(data(fog_dark,"combined"))["luma"]
    assert fog_gain>0,("volume illumination positive missing",mode)
    shadow_pixels=sum(a!=b for a,b in zip(data(fog_shadow,"combined"),data(fog_clear,"combined")))
    blocker_pixels=sum(a!=b for a,b in zip(data(fog_shadow,"combined"),data(fog_unblocked,"combined")))
    metrics[mode]={"direct_shadow_luma":shadow_gain,"volume_light_gain":fog_gain,
                   "fog_shadow_toggle_pixels":shadow_pixels,"fog_blocker_removal_pixels":blocker_pixels,
                   "fog_shadow_luma":meter(data(fog_shadow,"combined"))["luma"],
                   "fog_clear_luma":meter(data(fog_clear,"combined"))["luma"]}
print("native volumetric shadow capability",json.dumps(metrics,sort_keys=True),flush=True)
(root/"measurements.json").write_text(json.dumps(metrics,indent=2))
print("native volumetric shadow capability measured with direct and view-depth controls",flush=True)

second=create("point_light","distinct second side light",xyz([42,-28,26])|
    {"LIGHT_RANGE":180,"LIGHT_SIZE":0,"LIGHT_STRENGTH":2,"LIGHT_VOLUME_STRENGTH":1,"LIGHT_COLOR":"#FFBC80"})
ids.append(second)
call("set_light_shadows",targets=[{"save_id":second,"shadows":True}])
assert call("get_timeline",save_id=second)["casts_shadows"]
print("FOG_ATLAS_FIXTURE",json.dumps({"first":light,"second":second}),flush=True)
two=capture("two-point-atlas")
assert any(two[m]["combined"][0]!=fog_shadow[m]["combined"][0] for m in two)
hidden(second,True)
assert equivalent(capture("one-point-atlas-restored"),fog_shadow)
print("native point atlas two-light and one-light control complete",flush=True)
