import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native cinematic look review")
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



def block(name, pos, size, color, **other):
    return create("cube",name,dict(zip(("POS_X","POS_Y","POS_Z"),pos)) |
                  dict(zip(("SCA_X","SCA_Y","SCA_Z"),size)) |
                  {"RGB_MUL":color,"ROUGHNESS":.72} | other)


def luma(p):
    return (54*p[0]+183*p[1]+19*p[2])/256


def quantile(xs,q):
    return sorted(xs)[int((len(xs)-1)*q)]


def metrics(on, off):
    region=set()
    for y in range(12,height-20):
        for x in range(12,width-12):
            i=3*(y*width+x)
            if max(abs(a-b) for a,b in zip(on[i:i+3],off[i:i+3]))>=22:
                region.add(y*width+x)
    components=[]
    while region:
        stack=[region.pop()]
        component=set(stack)
        while stack:
            p=stack.pop()
            x=p%width
            for q in (p-width,p+width,p-1 if x else -1,p+1 if x<width-1 else -1):
                if q in region:
                    region.remove(q)
                    stack.append(q)
                    component.add(q)
        components.append(component)
    component=max(components,key=len,default=set())
    if not component:
        return {"pass":False,"reason":"no visible subject silhouette"}
    pixels=[tuple(on[p*3:p*3+3]) for p in component]
    ys=[luma(p) for p in pixels]
    fraction=len(component)/(width*height)
    box=[min(p%width for p in component),min(p//width for p in component),
         max(p%width for p in component)+1,max(p//width for p in component)+1]
    edges=[p for p in component if any(q not in component for q in (p-width,p+width,p-1,p+1))]
    contrast=quantile([abs(luma(on[p*3:p*3+3])-luma(off[p*3:p*3+3])) for p in edges],.5)
    clip=sum(min(p)>=250 for p in pixels)/len(pixels)
    frame_clip=sum(min(on[i:i+3])>=250 for i in range(0,len(on),3))/(width*height)
    detail=quantile(ys,.75)-quantile(ys,.25)
    black=sum(max(p)<=12 for p in pixels)/len(pixels)
    chroma=sum(max(p)-min(p)>=18 for p in pixels)/len(pixels)
    inside=box[0]>14 and box[1]>14 and box[2]<width-14 and box[3]<height-22
    ok=.015<=fraction<=.35 and inside and clip<=.015 and frame_clip<=.005 and black<.25 and detail>=12 and contrast>=9 and chroma>=.15
    return {"pass":ok,"silhouette_fraction":fraction,"bbox":box,"median_boundary_contrast":contrast,
            "subject_white_clip":clip,"global_white_clip":frame_clip,"subject_black":black,
            "subject_luma_iqr":detail,"subject_chroma_fraction":chroma,
            "median_luma":quantile(ys,.5),"score":detail+contrast+40*chroma-200*clip-100*black}


def hide_subject(hidden):
    for sid in subject:
        call("set_timeline_flags",save_id=sid,hide=hidden)


def pair(frame,label):
    on=preview(camera,frame,"realistic",label+"-beauty")
    hide_subject(True)
    try:
        off=preview(camera,frame,"realistic",label+"-no-subject")
    finally:
        hide_subject(False)
    assert preview(camera,frame,"realistic",label+"-restored")==on, ("visibility restore mismatch",label)
    return on,metrics(on,off)


assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="Lantern keeper",folder=str(root/"project"))
call("set_playback",tempo=30,marker=0,playing=False)
call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#454759",
     sky_color="#141B2A",ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1)
floor=block("slate floor",(0,0,-3),(18,16,.25),"#344052")
back=block("back wall",(0,70,37),(18,.35,6),"#29344A")
for x in (-60,-30,30,60):
    block("recessed wall rib",(x,62,28),(.36,.55,4),"#46526A")
for x in (-34,34):
    block("midground column",(x,25,22),(.65,.8,3),"#3D4B61")
    block("column capital",(x,25,46),(.9,.9,.25),"#5B6576")
for x in (-56,56):
    block("foreground pillar",(x,-44,21),(.7,.7,3),"#222D3C")
for y in (-40,-10,20,50):
    block("floor seam",(0,y,0),(12,.035,.035),"#758091")
block("low keeper step",(0,0,.3),(2.4,1.8,.18),"#526071")
subject=[]
def character(name,pos,size,color,**other):
    sid=block(name,pos,size,color,**other)
    subject.append(sid)
    return sid

body=character("keeper torso",(0,0,28),(1.0,.55,1.25),"#A85839")
head=character("keeper head",(0,0,45),(.9,.8,.8),"#94B7AF")
character("keeper visor",(0,-6.2,46),(.76,.09,.27),"#22364A")
for x in (-3.3,3.3):
    character("keeper eye",(x,-7,46),(.15,.07,.12),"#C4DCCC")
character("keeper neck",(0,0,38),(.42,.38,.25),"#303B4B")
for x in (-4.4,4.4):
    character("keeper shin",(x,0,10),(.44,.44,.95),"#2D6076")
    character("keeper boot",(x,-2,3),(.49,.64,.25),"#303B4B")
left=character("keeper near arm",(-11,0,29),(.36,.44,.9),"#D29962")
right=character("keeper lantern arm",(11,-2,28),(.36,.44,.9),"#A95E43")
lantern=character("keeper lantern",(12,-7,17),(.38,.38,.42),"#E3AE64")
character("keeper chest token",(0,-4.8,30),(.23,.09,.28),"#E3BE77")
key=create("area_light","warm overhead key",{"POS_X":-28,"POS_Y":-22,"POS_Z":78,"ROT_X":90,"ROT_Z":0,
    "LIGHT_RANGE":180,"LIGHT_STRENGTH":.6,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD2A0",
    "LIGHT_AREA_SIZE_X":68,"LIGHT_AREA_SIZE_Z":68})
call("set_area_light_shape",save_id=key,shape="disk")
fill=create("point_light","cool side fill",{"POS_X":40,"POS_Y":-35,"POS_Z":40,"LIGHT_RANGE":140,
    "LIGHT_STRENGTH":.65,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#95BCFF"})
bounce=create("point_light","warm form light",{"POS_X":-24,"POS_Y":-48,"POS_Z":32,"LIGHT_RANGE":150,
    "LIGHT_STRENGTH":1,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD0A0"})
rim=create("point_light","cool edge",{"POS_X":20,"POS_Y":35,"POS_Z":51,"LIGHT_RANGE":100,
    "LIGHT_STRENGTH":.8,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#8BAAFF"})
mist=create("cube","optional background haze",{"POS_Y":42,"POS_Z":35,"SCA_X":8,"SCA_Y":2,"SCA_Z":3,
    "FOG_VOLUME_ENABLED":True,"FOG_VOLUME_DENSITY":.008,"FOG_VOLUME_SCATTERING":.4,"FOG_VOLUME_COLOR":"#A0B5D5"})
call("set_timeline_flags",save_id=mist,hide=True)
camera=create("camera","keeper reveal",{"POS_X":-12,"POS_Y":-155,"POS_Z":29,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})
keys(camera,[(0,{"POS_X":-12,"POS_Y":-155,"TRANSITION":"linear"}),
             (30,{"POS_X":2,"POS_Y":-148,"TRANSITION":"linear"}),
             (60,{"POS_X":12,"POS_Y":-142,"TRANSITION":"linear"})])
keys(right,[(0,{"ROT_X":0,"TRANSITION":"linear"}),(30,{"ROT_X":-8,"TRANSITION":"linear"}),(60,{"ROT_X":0})])
keys(lantern,[(0,{"POS_Z":17,"TRANSITION":"linear"}),(30,{"POS_Z":19,"TRANSITION":"linear"}),(60,{"POS_Z":17})])
for f in (0,30,55):
    call("set_playback",marker=f,playing=False)
    report=call("get_camera_framing",camera_save_id=camera,target_save_ids=[head,body],width=width,height=height)
    assert all(x["status"]=="in_frame" and x["safe80"] and x["optical_depth"]>0 for x in report["targets"]),report

call("set_playback",marker=30,playing=False)
profiles=[(.18,.32,.42,.5,False),(.45,.55,.8,.65,False),
          (.8,.85,1.4,1.0,False),(.45,.55,.8,.65,True)]
def apply(profile):
    a,b,c,d,m=profile
    for sid,strength,volume in ((key,a,0),(fill,b,0),(bounce,c,0),(rim,d,.08 if m else 0)):
        call("set_timeline_values",save_id=sid,frame=0,values={"LIGHT_STRENGTH":strength,"LIGHT_VOLUME_STRENGTH":volume})
    call("set_timeline_flags",save_id=mist,hide=not m)

evaluations=[]
images=[]
for i,profile in enumerate(profiles):
    apply(profile)
    rgb,m=pair(30,f"look-{i}")
    images.append(rgb)
    evaluations.append({"profile":profile,**m})
write_png(root/"look-comparison.png",width*2,height*2,
          [b"".join(images[group*2+i][y*width*3:(y+1)*width*3] for i in range(2))
           for group in range(2) for y in range(height)])
(root/"look-review.json").write_text(json.dumps(evaluations,indent=2),encoding="utf-8")
good=[(i,m) for i,m in enumerate(evaluations) if m["pass"]]
assert good,("no lighting profile met exposure/readability gates; inspect look-comparison.png",evaluations)
selected=max(good,key=lambda pair:pair[1]["score"])[0]
apply(profiles[selected])
references={}
reviews={}
for f in (0,30,55):
    references[f],reviews[f]=pair(f,f"final-{f:02}")
    assert reviews[f]["pass"],("selected look fails framing/readability over time",f,reviews[f])
assert len(set(map(digest,references.values())))==3
call("set_playback",marker=30,playing=False)
saved=call("project_action",action="save")
project=Path(saved["path"])
source=project.read_bytes()
call("project_action",action="open",path=str(project))
call("set_playback",marker=30,playing=False)
assert preview(camera,30,"realistic","reopened")==references[30], "reopen look changed"
preflight=call("render_preflight",camera_save_id=camera,start_frame=0,end_frame=60,output_path=str(root/"frames"))
assert preflight["ready"] and not preflight["blockers"] and preflight["missing_resources"]==0,preflight
job=call("export_image_sequence",camera_save_id=camera,output_directory=str(root/"frames"),
         start_frame=0,end_frame=60,width=width,height=height,fps=6,renderer="realistic",samples=4,watermark=False)
assert job["started"] and job["total_frames"]==12,job
status=wait_terminal(job["job_id"])
assert status["state"]=="succeeded" and status["frames_done"]==status["total_frames"]==12,status
files=sorted((root/"frames").glob("frame_*.png"),key=lambda p:int(p.stem.split("_")[-1]))
assert len(files)==12
frames=[decode(p.read_bytes()) for p in files]
assert len(set(map(digest,frames)))==12
assert all(frames[f//5]==rgb for f,rgb in references.items())
write_png(root/"contact-sheet.png",width*4,height*3,
          [b"".join(frames[g*4+i][y*width*3:(y+1)*width*3] for i in range(4))
           for g in range(3) for y in range(height)])
assert project.read_bytes()==source
report={"selected_profile":profiles[selected],"evaluation":evaluations,"frame_reviews":reviews,
        "frames":12,"fps":6,"samples":4,"width":width,"height":height,
        "elapsed_seconds":round(time.monotonic()-start_time,3),"trace":trace}
(root/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
print("native cinematic look review passed non-clipping silhouette contrast and exact exported references",
      json.dumps({"selected":selected,"reviews":reviews}),flush=True)
