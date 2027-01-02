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

parser=argparse.ArgumentParser(description="native directional key and fill")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
width,height=320,240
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

def set_power(sid,power):
    call("set_timeline_values",save_id=sid,frame=0,values={"LIGHT_STRENGTH":power})

def pose():
    call("set_playback",marker=0,tempo=30,playing=False)
    call("select_timelines",save_ids=[subject])

def framing():
    rows=call("get_camera_framing",camera_save_id=camera,target_save_ids=list(probes.values()),width=width,height=height)
    assert rows["projection"]=="unshaken_perspective"
    out={}
    for label,sid in probes.items():
        row=next(row for row in rows["targets"] if row["save_id"]==sid)
        assert row["status"]=="in_frame" and row["safe80"],row
        x,y=[int(a*n) for a,n in zip(row["uv"],(width,height))]
        out[label]=(x-3,y-3,x+4,y+4)
    a,b=out.values()
    assert a[2]<=b[0] or b[2]<=a[0] or a[3]<=b[1] or b[3]<=a[1],out
    return out

def meter(rgba,box):
    pixels=[rgba[(y*width+x)*4:(y*width+x+1)*4] for y in range(box[1],box[3]) for x in range(box[0],box[2])]
    assert len(pixels)==49 and all(p[3]==255 for p in pixels),("probe not fully on subject",box)
    luma=[(2126*r+7152*g+722*b+5000)//10000 for r,g,b,a in pixels]
    return {"luma":sum(luma)/len(luma),"rgb":[sum(p[c] for p in pixels)/len(pixels) for c in range(3)],
            "black":sum(p[:3]==b"\0\0\0" for p in pixels),"white":sum(p[:3]==b"\xff\xff\xff" for p in pixels),
            "channel_clipped":sum(any(c==255 for c in p[:3]) for p in pixels)}

def state():
    return call("get_app_state"),{sid:call("get_timeline",save_id=sid) for sid in ids},project.read_bytes()

def capture(label):
    pose()
    before=state()
    assert framing()==regions
    images={}
    for mode in ("standard","realistic"):
        args=dict(camera_save_id=camera,renderer=mode,frame=0,width=width,height=height,
                  remove_background=True,tone_histogram=True)
        if mode=="realistic":
            args["samples"]=4
        def render():
            result=call("render_camera_frame",raw=True,**args)
            rgb=base64.b64decode(result["content"][1]["data"],validate=True)
            meta=json.loads(result["content"][0]["text"])
            assert meta["camera_save_id"]==camera and meta["frame"]==0 and (meta["width"],meta["height"])==(width,height)
            return rgb,meta
        png,meta=render()
        assert render()[0]==png
        (root/(label+"-"+mode+".png")).write_bytes(png)
        rgba=decode(png)
        alpha=rgba[3::4]
        opaque=alpha.count(255)
        assert 100<opaque<width*height-100,("invalid silhouette",opaque)
        met={key:meter(rgba,box) for key,box in regions.items()}
        opaque_pixels=[rgba[i:i+3] for i in range(0,len(rgba),4) if rgba[i+3]==255]
        metrics=dict(meters=met,opaque=opaque,partial=sum(0<a<255 for a in alpha),transparent=alpha.count(0),
                     clipped=sum(any(c==255 for c in p) for p in opaque_pixels),
                     hash=hashlib.sha256(png).hexdigest(),alpha_hash=hashlib.sha256(alpha).hexdigest())
        print("native lighting probe",label,mode,json.dumps(metrics,sort_keys=True),flush=True)

        geometry={}
        for layer in ("depth","mask"):
            geometry_args=dict(args,render_pass=layer,remove_background=False)
            def render_geometry():
                result=call("render_camera_frame",raw=True,**geometry_args)
                meta=json.loads(result["content"][0]["text"])
                assert meta["render_pass"]==layer and meta["camera_save_id"]==camera and meta["frame"]==0
                return base64.b64decode(result["content"][1]["data"],validate=True)
            image=render_geometry()
            assert image==render_geometry(),("nondeterministic geometry pass",label,mode,layer)
            pixels=decode(image)
            outside=pixels[:3]
            for box in regions.values():
                x,y=(box[0]+3,box[1]+3)
                assert pixels[(y*width+x)*4:(y*width+x)*4+3]!=outside,("geometry pass missing subject",label,mode,layer)
            (root/(label+"-"+mode+"-"+layer+".png")).write_bytes(image)
            geometry[layer]=image
        print("native lighting geometry",label,mode,json.dumps({k:hashlib.sha256(v).hexdigest() for k,v in geometry.items()},sort_keys=True),flush=True)
        images[mode]=(png,alpha,metrics,geometry)
    assert state()==before,("read-only lighting review mutated scene",label)
    return images

assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="directional-lighting",folder=str(root/"scene"))
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#383838",sky_color="#202020",brightness=1)
subject=create("cube","neutral subject",xyz([0,0,0])|{"RGB_MUL":"#808080","ROUGHNESS":.9})
camera=create("camera","fixed subject camera",{"CAM_FOV":35})
call("camera_look_at",save_id=camera,frame=0,pos=[-35,-55,23],target=[0,0,8])
authored=next(k["values"] for k in call("get_timeline",save_id=camera)["keyframes"] if k["frame"]==0)
rotation={k:float(f"{v:.5f}") for k,v in authored.items() if k in ("ROT_X","ROT_Y","ROT_Z")}
call("set_timeline_values",save_id=camera,frame=0,values=rotation)

probes={label:create("controller",label,xyz(pos))
        for label,pos in (("key_plane",[-8,0,4]),("fill_plane",[0,-8,4]))}
keylight=create("point_light","warm side key",xyz([-42,0,14])|
    {"LIGHT_STRENGTH":0,"LIGHT_RANGE":100,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD8B0"})
filllight=create("point_light","cool front fill",xyz([0,-42,14])|
    {"LIGHT_STRENGTH":0,"LIGHT_RANGE":100,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#BCD5FF"})
ids=[subject,camera,keylight,filllight,*probes.values()]
pose()
regions=framing()
print("native lighting projected regions",json.dumps(regions,sort_keys=True),flush=True)
project=Path(call("project_action",action="save")["path"])
base=capture("ambient")
set_power(keylight,.8)
key=capture("key")
set_power(keylight,0)
set_power(filllight,.45)
fill=capture("fill")
set_power(keylight,.8)
both=capture("key-fill")
assert call("history_action",action="undo")["ok"]
undo=capture("undo")
assert all(undo[m][0]==fill[m][0] for m in both)
assert call("history_action",action="redo")["ok"]
redo=capture("redo")
assert all(redo[m][0]==both[m][0] for m in both)
assert call("project_action",action="save")["saved"]
assert call("project_action",action="open",path=str(project))["loaded"]
reopen=capture("reopen")
assert all(reopen[m][0]==both[m][0] for m in both)
report={}
for mode in both:
    assert all(sample[mode][3]==base[mode][3] for sample in (key,fill,both,undo,redo,reopen)),("geometry pass changed",mode)
    alpha_changes=[sum(a!=b for a,b in zip(sample[mode][1],base[mode][1])) for sample in (key,fill,both)]
    if mode=="realistic":
        assert alpha_changes==[0,0,0],("realistic alpha changed",mode,alpha_changes)
    print("native lighting beauty alpha changes",mode,alpha_changes,flush=True)
    a,k,f,b=[sample[mode][2] for sample in (base,key,fill,both)]
    def gain(after,before,region):
        return after["meters"][region]["luma"]-before["meters"][region]["luma"]
    results={"key_gain":gain(k,a,"key_plane"),"key_cross":gain(k,a,"fill_plane"),
             "fill_gain":gain(f,a,"fill_plane"),"fill_cross":gain(f,a,"key_plane"),
             "combined_fill":gain(b,k,"fill_plane"),"combined_key":gain(b,f,"key_plane"),
             "beauty_alpha_changes":alpha_changes,"combined_clipping":b["clipped"],"key_clipping":k["clipped"],"opaque":b["opaque"]}
    report[mode]=results
    assert results["key_gain"]>0 and results["fill_gain"]>0 and results["combined_fill"]>0 and results["combined_key"]>0,results
    assert results["key_gain"]>results["key_cross"] and results["fill_gain"]>results["fill_cross"],results
    assert b["meters"]["fill_plane"]["channel_clipped"]==0 and b["meters"]["key_plane"]["channel_clipped"]==0,results
print("native directional lighting measurements",json.dumps(report,sort_keys=True),flush=True)
(root/"measurements.json").write_text(json.dumps({"regions":regions,"measurements":report},indent=2))
print("native directional lighting fixed-camera key and fill, exact geometry passes and history",flush=True)
