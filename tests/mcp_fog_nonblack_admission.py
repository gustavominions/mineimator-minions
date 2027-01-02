import argparse
import base64
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser=argparse.ArgumentParser(description="native nonblack volumetric light admission")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
width,height=160,120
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





modes=("standard","realistic")
diagnostic=Path(os.environ["MINEIMATOR_FOG_HDR_DIAGNOSTIC"])
def diagnostics():
    return [json.loads(line) for line in diagnostic.read_text().splitlines()] if diagnostic.exists() else []


def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        app=call("get_app_state")
        if app["assets_ready"] and app["render_queue"]["editor_idle"] and not app["window_state"] and not app["placing"]:
            return app
        time.sleep(.1)
    raise AssertionError("editor not ready")

def xyz(v):
    return dict(zip(("POS_X","POS_Y","POS_Z"),v))

def key(sid,**values):
    call("set_timeline_values",save_id=sid,frame=0,values=values)

def visible(sids,shown):
    for sid in sids:
        call("set_timeline_flags",save_id=sid,hide=not shown)

def output(sid,power):
    result=call("set_light_output_keys",targets=[{"save_id":sid,"frame":0,"strength":power}])
    assert len(result["targets"])==1 and result["targets"][0]["strength"]==power

def exr(data):
    assert struct.unpack_from("<II",data)==(20000630,2)
    cursor=8
    attrs={}
    def string():
        nonlocal cursor
        end=data.index(0,cursor)
        value=data[cursor:end].decode("ascii")
        cursor=end+1
        return value
    while data[cursor]:
        name,kind=string(),string()
        size=struct.unpack_from("<I",data,cursor)[0]
        cursor+=4
        attrs[name]=(kind,data[cursor:cursor+size])
        cursor+=size
    cursor+=1
    assert attrs["compression"]==("compression",b"\0")
    assert attrs["dataWindow"]==("box2i",struct.pack("<iiii",0,0,width-1,height-1))
    assert attrs["displayWindow"]==attrs["dataWindow"]
    ch=attrs["channels"][1]
    assert ch==b"".join(name+b"\0"+struct.pack("<iB3xii",2,0,1,1) for name in (b"A",b"B",b"G",b"R"))+b"\0"
    offsets=struct.unpack_from("<"+"Q"*height,data,cursor)
    rows=[]
    for y,offset in enumerate(offsets):
        assert struct.unpack_from("<II",data,offset)==(y,width*16)
        vals=struct.unpack_from("<"+"f"*(width*4),data,offset+8)
        rows.extend([(vals[3*width+x],vals[2*width+x],vals[width+x],vals[x]) for x in range(width)])
    assert len(rows)==width*height and all(math.isfinite(v) for p in rows for v in p)
    return rows

def state():
    app=ready()
    details=call("get_timelines",save_ids=lights,include_keyframes=True,include_children=False)["timelines"]
    return app,details,project.read_bytes()

def capture(label,hdr=False):
    before=state()
    assert [r["save_id"] for r in call("list_timelines",limit=128,compact=True)["timelines"] if r["save_id"] in lights]==lights
    out={}
    for mode in modes:
        args=dict(camera_save_id=camera,renderer=mode,frame=0,width=width,height=height)
        if mode=="realistic":
            args["samples"]=2
        ep=root/(label+"-"+mode+".exr")
        if hdr and mode=="realistic":
            args["exr_path"]=str(ep)
        start=len(diagnostics())
        begin=time.perf_counter()
        result=call("render_camera_frame",raw=True,**args)
        render_seconds=time.perf_counter()-begin
        meta=json.loads(result["content"][0]["text"])
        assert meta["camera_save_id"]==camera and meta["frame"]==0 and (meta["width"],meta["height"])==(width,height)
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        rgba=decode(png)
        (root/(label+"-"+mode+".png")).write_bytes(png)
        image=None
        native_source=None
        export_max=None
        if hdr and mode=="realistic":
            exported=exr(ep.read_bytes())
            export_max=max(v for p in exported for v in p[:3])
            rec=[row for row in diagnostics()[start:] if row["mode"]==2]
            assert len(rec)==2 and sorted(row["sample"] for row in rec)==[0,1],rec
            rec.sort(key=lambda row:row["sample"])
            assert all(row["format"] in ("float16","float32") and row["finite"]==243 and len(row["roi"])==243 for row in rec),rec
            assert len(set(row["format"] for row in rec))==1,rec
            native_source=rec[0]["format"]
            image=[(row["roi"][i],row["roi"][i+1],row["roi"][i+2],1) for row in rec for i in range(0,243,3)]
            assert all(0<=v<1 for p in image for v in p[:3]),("actual post-fog native HDR aggregate saturated",label,rec)
            print("native fog actual HDR surfaces",label,json.dumps([{k:v for k,v in row.items() if k!="roi"} for row in rec],sort_keys=True),flush=True)
            (root/(label+"-native-hdr.json")).write_text(json.dumps(rec,indent=2))
        out[mode]=(png,rgba,image,native_source)
        print("native fog admission sample",label,mode,json.dumps({
            "render_rpc_seconds":render_seconds,"png":hashlib.sha256(png).hexdigest(),"hdr":hashlib.sha256(ep.read_bytes()).hexdigest() if image is not None else None,
            "hdr_source":meta.get("exr_source"),"export_rgb_max":export_max,"native_hdr_format":native_source,"hdr_rgb_max":max(v for p in image for v in p[:3]) if image is not None else None},sort_keys=True),flush=True)
    assert state()==before,("native read-only state changed",label)
    return out

def equal(a,b):
    return all(a[m][0]==b[m][0] for m in modes)

def changed(a,b,m):
    return sum(x!=y for x,y in zip(a[m][1][::4],b[m][1][::4]))

ready()
call("project_action",action="new",name="fog-nonblack-budget",folder=str(root/"scene"))
camera=call("create_object",type="camera",name="camera")["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-200,80],target=[0,0,24],frame=0)
angles=call("get_timeline",save_id=camera)["values"]
key(camera,**{axis:round(angles.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
call("set_environment",sunlight_strength=0,sunlight_volume_strength=0,sunlight_color="#000000",ambient_color="#000000",
     sky_color="#000000",ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1,wind=False)
call("set_color_grading",gamma=2.2)
volume=call("create_object",type="cube",name="local volume",values={"POS_Z":24,"SCA_X":5,"SCA_Y":5,
     "SCA_Z":5,"FOG_VOLUME_ENABLED":True,"FOG_VOLUME_DENSITY":.08,"FOG_VOLUME_SCATTERING":1,
     "FOG_VOLUME_ABSORPTION":0,"FOG_VOLUME_COLOR":"#FFFFFF"})["save_id"]
far=[1000,1000,1000]
near=[-36,-64,48]
lights=[]
for n in range(32):
    sid=call("create_object",type="point_light",name=f"nonblack light {n:02d}",values=xyz(far)|
        {"LIGHT_RANGE":16,"LIGHT_STRENGTH":.5,"LIGHT_VOLUME_STRENGTH":1,"LIGHT_COLOR":"#FFFFFF"})["save_id"]
    call("add_keyframe",save_id=sid,frame=0,values={"LIGHT_COLOR":"#FFFFFF"})
    lights.append(sid)
call("set_light_shadows",targets=[{"save_id":sid,"shadows":False} for sid in lights])
assert all(not call("get_timeline",save_id=sid)["casts_shadows"] for sid in lights)
order=[r["save_id"] for r in call("list_timelines",limit=128,compact=True)["timelines"] if r["save_id"] in lights]
assert len(order)==len(set(order))==32 and set(order)==set(lights)
lights=order
first,last=lights[0],lights[-1]
print("native fog admission order",json.dumps(lights),flush=True)
call("set_playback",marker=0,playing=False)
call("select_timelines",save_ids=[])
project=Path(call("project_action",action="save")["path"])
visible(lights,False)
off=capture("all-off")
visible(lights,True)
far_only=capture("far-only")
assert equal(far_only,off),"out-of-range lights affected volume"
key(first,**xyz(near),LIGHT_RANGE=200)
visible(lights[1:],False)
first_only=capture("useful-first-only")
visible(lights[1:],True)
first_all=capture("useful-first-all")
key(first,**xyz(far),LIGHT_RANGE=16)
key(last,**xyz(near),LIGHT_RANGE=200)
visible(lights[:-1],False)
last_only=capture("useful-last-only")
visible(lights[:-1],True)
last_all=capture("useful-last-all")
assert equal(first_only,last_only),"identical useful positional controls differ"
assert all(changed(off,first_only,m)>64 for m in modes),"useful light did not illuminate volume"
for sid in lights:
    key(sid,**xyz(near),LIGHT_RANGE=200)
    output(sid,.02)
visible([last],False)
overlap31=capture("overlap-31",True)
visible([last],True)
overlap32=capture("overlap-32",True)
visible([last],False)
output(first,.04)
weighted=capture("overlap-31-weighted-to-32",True)
output(first,.02)
assert equal(capture("overlap-31-restored"),overlap31)
visible([last],True)
assert equal(capture("overlap-32-restored"),overlap32)
source=overlap31["realistic"][3]
assert source==overlap32["realistic"][3]==weighted["realistic"][3]
a,b,c=[frame["realistic"][2] for frame in (overlap31,overlap32,weighted)]
def ulp_half(v):
    return max(2.**-24,2.**(math.floor(math.log2(v))-10)) if v>0 else 2.**-24
informative=[]
for i,(p,q,r) in enumerate(zip(a,b,c)):
    for k in range(3):
        u,v,w=p[k],q[k],r[k]
        if w-u>4*ulp_half(max(u,w)):
            informative.append((u,v,w))
assert len(informative)>64,"HDR weighted reference does not resolve the additional light"
exact31=sum(v==u for u,v,w in informative)
within32=sum(abs(v-w)<=2*ulp_half(max(v,w)) for u,v,w in informative)
closer32=sum(abs(v-w)<abs(v-u) for u,v,w in informative)
metrics={"useful_first":{m:first_all[m][0]==first_only[m][0] for m in modes},
         "useful_last":{m:last_all[m][0]==last_only[m][0] for m in modes},
         "last_vs_off":{m:changed(last_all,off,m) for m in modes},
         "first_positive":{m:changed(first_only,off,m) for m in modes},
         "hdr_source":source,"hdr_informative":len(informative),"hdr_exact31":exact31,
         "hdr_within32":within32,"hdr_closer32":closer32,
         "hdr_weighted_delta_mean":sum(w-u for u,v,w in informative)/len(informative),
         "hdr_observed_delta_mean":sum(v-u for u,v,w in informative)/len(informative),
         "standard_overlap_changed":changed(overlap31,overlap32,"standard"),
         "standard_weighted_changed":changed(overlap31,weighted,"standard")}
print("native nonblack fog admission oracle",json.dumps(metrics,sort_keys=True),flush=True)
(root/"measurements.json").write_text(json.dumps(metrics,indent=2))
assert all(metrics["useful_first"].values()) and all(metrics["useful_last"].values()),"out-of-range nonblack lights starved useful local volume light"
assert within32==len(informative) and closer32==len(informative), "32 genuinely overlapping lights lost radiance against HDR weighted oracle"

# Two overlapping evaluated volumes, independently weighted page, with nonzero sun/emission.
call("set_environment",sunlight_strength=.02,sunlight_volume_strength=1,sunlight_color="#FFFFFF")
key(volume,FOG_EMISSIVE_STRENGTH=.003,FOG_EMISSIVE_COLOR="#FFFFFF")
second=call("create_object",type="cube",name="overlap volume",values={"POS_X":4,"POS_Z":25,"SCA_X":4,"SCA_Y":4,
    "SCA_Z":4,"FOG_VOLUME_ENABLED":True,"FOG_VOLUME_DENSITY":.035,"FOG_VOLUME_SCATTERING":.8,
    "FOG_VOLUME_ABSORPTION":.2,"FOG_VOLUME_COLOR":"#FFFFFF",
    "FOG_EMISSIVE_STRENGTH":.003,"FOG_EMISSIVE_COLOR":"#FFFFFF"})["save_id"]
for sid in lights:
    output(sid,.008)
call("select_timelines",save_ids=[])
def native_depth(label):
    before=state()
    out={}
    for mode in modes:
        args=dict(camera_save_id=camera,renderer=mode,frame=0,width=width,height=height,render_pass="depth")
        if mode=="realistic":
            args["samples"]=2
        reply=call("render_camera_frame",raw=True,**args)
        png=base64.b64decode(reply["content"][1]["data"],validate=True)
        meta=json.loads(reply["content"][0]["text"])
        assert meta["render_pass"]=="depth"
        (root/(label+"-"+mode+"-depth.png")).write_bytes(png)
        out[mode]=png
    assert state()==before
    return out
visible([last],False)
multi31=capture("multi-31",True)
depth31=native_depth("multi-31")
visible([last],True)
multi32=capture("multi-32",True)
depth32=native_depth("multi-32")
visible([last],False)
output(first,.016)
multiweighted=capture("multi-31-weighted",True)
depthweighted=native_depth("multi-31-weighted")
assert depth31==depth32==depthweighted,"light pages changed geometry depth"
assert multi31["realistic"][1][3::4]==multi32["realistic"][1][3::4]==multiweighted["realistic"][1][3::4],"light pages changed alpha"
pa,pb,pc=[f["realistic"][2] for f in (multi31,multi32,multiweighted)]
checks=[(u,v,w) for p,q,r in zip(pa,pb,pc) for u,v,w in zip(p[:3],q[:3],r[:3]) if w-u>8*ulp_half(max(u,w))]
assert len(checks)>64,("multi volume weighted reference insufficient",len(checks))
within=sum(abs(v-w)<=4*ulp_half(max(v,w)) for u,v,w in checks)
closer=sum(abs(v-w)<abs(v-u) for u,v,w in checks)
print("native overlapping fog pages oracle",json.dumps({"informative":len(checks),"within32":within,"closer32":closer,"weighted_delta":sum(w-u for u,v,w in checks)/len(checks),
    "observed_delta":sum(v-u for u,v,w in checks)/len(checks),"exact_depth":True,"exact_realistic_alpha":True},sort_keys=True),flush=True)
assert within==closer==len(checks),"multi volume scattering/opacity differed from weighted oracle"

print("native nonblack fog admission and 32 overlapping HDR aggregate verified",flush=True)
