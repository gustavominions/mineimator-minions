import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native two-shot articulated movement")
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
    p={"frame":frame,"renderer":renderer,"width":width,"height":height}
    if camera is not None:
        p["camera_save_id"]=camera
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
    global rid
    assert subject and len(subject)<=32 and len(set(subject))==len(subject)
    began=time.monotonic()
    requests=[]
    for sid in subject:
        rid+=1
        requests.append({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                         "params":{"name":"set_timeline_flags","arguments":{"save_id":sid,"hide":hidden}}})
    request=urllib.request.Request(url,json.dumps(requests).encode(),
                                   headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(request,timeout=120) as response:
        replies=json.load(response)
    assert isinstance(replies,list) and len(replies)==len(requests),replies
    expected=[r["id"] for r in requests]
    actual=[r["id"] for r in replies]
    assert actual==expected and len(set(actual))==len(actual),(expected,actual)
    for sid,reply in zip(subject,replies):
        assert reply.get("jsonrpc")=="2.0" and "error" not in reply,reply
        result=reply["result"]
        assert not result.get("isError"),(sid,result)
        summary=json.loads(result["content"][0]["text"])
        assert summary["save_id"]==sid and summary["hide"] is hidden,(sid,hidden,summary)
    trace.append({"tool":"set_timeline_flags_batch","calls":len(requests),
                  "ms":round((time.monotonic()-began)*1000,2)})


def pair(frame,label,on):
    beauty=root/(label+"-beauty.png")
    beauty.write_bytes((root/f"explicit-cut-{frame:02}.png").read_bytes())
    assert decode(beauty.read_bytes())==on
    hide_subject(True)
    try:
        off=preview(camera,frame,"realistic",label+"-no-subject")
    finally:
        hide_subject(False)
    assert preview(camera,frame,"realistic",label+"-restored")==on, ("visibility restore mismatch",label)
    return on,metrics(on,off)



import math

def child(kind,name,parent,values):
    return call("create_object",type=kind,name=name,parent_save_id=parent,values=values)["save_id"]

def part(name,parent,pos,size,color):
    sid=child("cube",name,parent,dict(zip(("POS_X","POS_Y","POS_Z"),pos)) |
              dict(zip(("SCA_X","SCA_Y","SCA_Z"),size)) |
              {"RGB_MUL":color,"ROUGHNESS":.72})
    subject.append(sid)
    return sid

def world(sid):
    return call("get_timeline",save_id=sid)["world_pos"]

def near(a,b,tol=0.12):
    return len(a)==len(b) and all(abs(x-y)<tol for x,y in zip(a,b))

def pose(frame):
    call("set_playback",marker=frame,playing=False)

assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="Keeper crossing",folder=str(root/"project"))
call("set_playback",tempo=30,marker=0,playing=False)
call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#454759",
     sky_color="#141B2A",ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1)
block("slate floor",(0,0,-2),(18,16,.25),"#344052")
block("back wall",(0,70,37),(18,.35,6),"#29344A")
for x in (-60,-30,30,60):
    block("recessed wall rib",(x,62,28),(.36,.55,4),"#46526A")
for x in (-34,34):
    block("midground column",(x,25,22),(.65,.8,3),"#3D4B61")
    block("column capital",(x,25,46),(.9,.9,.25),"#5B6576")
for x in (-56,56):
    block("foreground pillar",(x,-44,21),(.7,.7,3),"#222D3C")
for y in (-40,-10,20,50):
    block("floor seam",(0,y,0),(12,.035,.035),"#758091")

actor=create("folder","keeper root",{"POS_X":-6,"POS_Y":0,"POS_Z":0})
subject=[]
body=part("keeper torso",actor,(0,0,28),(1,.55,1.25),"#A85839")
head=part("keeper head",actor,(0,0,45),(.9,.8,.8),"#94B7AF")
part("keeper visor",actor,(0,-6.2,46),(.76,.09,.27),"#22364A")
for x in (-3.3,3.3):
    part("keeper eye",actor,(x,-7,46),(.15,.07,.12),"#C4DCCC")
part("keeper neck",actor,(0,0,38),(.42,.38,.25),"#303B4B")
feet=[]
shins=[]
for x in (-4,4):
    feet.append(part("keeper boot",actor,(x,-2,3),(.49,.64,.25),"#303B4B"))
    shins.append(part("keeper shin",actor,(x,0,10),(.44,.44,.95),"#2D6076"))
near_arm=child("folder","near shoulder",actor,{"POS_X":-11,"POS_Z":36})
far_arm=child("folder","lantern shoulder",actor,{"POS_X":11,"POS_Y":-2,"POS_Z":36})
part("near arm",near_arm,(0,0,-7),(.36,.44,.9),"#D29962")
part("lantern arm",far_arm,(0,0,-7),(.36,.44,.9),"#A95E43")
lantern=part("keeper lantern",far_arm,(1,-5,-19),(.38,.38,.42),"#E3AE64")
part("chest token",actor,(0,-4.8,30),(.23,.09,.28),"#E3BE77")

def root_x(f): return -6+12*min(f,30)/30
def step(f,side):
    start=0 if side==1 else 15
    end=start+15
    phase=min(1,max(0,(f-start)/15))
    beginning=-2 if side==1 else -10
    return beginning+12*phase,3+4*min(2*phase,2*(1-phase))
frames_authored=(0,5,10,15,20,25,30,45,60)
keys(actor,[(f,{"POS_X":root_x(f),"TRANSITION":"linear"}) for f in frames_authored])
for i in range(2):
    rows=[]
    shin_rows=[]
    for f in frames_authored:
        x,z=step(f,i)
        rows.append((f,{"POS_X":x-root_x(f),"POS_Z":z,"TRANSITION":"linear"}))
        shin_rows.append((f,{"POS_X":(x-root_x(f)+(-4 if i==0 else 4))/2,
                            "POS_Z":10+(z-3)*.5,"TRANSITION":"linear"}))
    keys(feet[i],rows)
    keys(shins[i],shin_rows)
keys(near_arm,[(0,{"ROT_X":-8,"TRANSITION":"linear"}),(15,{"ROT_X":8,"TRANSITION":"linear"}),
               (30,{"ROT_X":0,"TRANSITION":"linear"}),(60,{"ROT_X":0})])
keys(far_arm,[(0,{"ROT_X":0,"TRANSITION":"linear"}),(30,{"ROT_X":0,"TRANSITION":"linear"}),
              (45,{"ROT_X":-30,"POS_Z":40,"TRANSITION":"linear"}),(60,{"ROT_X":-42,"POS_Z":42})])
# Check evaluated world positions directly, not just authored local keys or detector summaries.
records={}
for f in frames_authored:
    pose(f)
    actual=[world(sid) for sid in feet]
    for i in range(2):
        x,z=step(f,i)
        assert near(actual[i],(x,-2,z)),("foot world trajectory",f,i,actual[i],(x,-2,z))
    assert near(world(actor),(root_x(f),0,0)),("root",f,world(actor))
    records[str(f)]={"root":world(actor),"feet":actual,"lantern":world(lantern)}
assert all(near(records[str(f)]["feet"][0],records["0"]["feet"][0]) for f in (5,10,15))
assert all(near(records[str(f)]["feet"][1],records["15"]["feet"][1]) for f in (20,25,30,45,60))
assert all(near(records[str(f)]["feet"][0],records["30"]["feet"][0]) for f in (45,60))
for f in (1,3,8,12,14,16,18,23,28,29,31,37,52):
    pose(f)
    assert near(world(actor),(root_x(f),0,0)),("interpolated root",f,world(actor))
    if f<15:
        assert near(world(feet[0]),records["0"]["feet"][0]),("interpolated planted left",f)
    elif f<30:
        assert near(world(feet[1]),records["15"]["feet"][1]),("interpolated planted right",f)
    else:
        assert all(near(world(sid),records["30"]["feet"][i]) for i,sid in enumerate(feet)),("stationary feet",f)
assert records["45"]["lantern"][2]>records["30"]["lantern"][2]+3,records
assert records["60"]["lantern"][2]>records["45"]["lantern"][2]+2,records
pose(52)
lantern52=world(lantern)
assert records["45"]["lantern"][2]<lantern52[2]<records["60"]["lantern"][2],("interpolated lantern rise",lantern52,records)
(root/"motion-world-review.json").write_text(json.dumps(records,indent=2),encoding="utf-8")

pose(0)
key=create("area_light","warm overhead key",{"POS_X":-28,"POS_Y":-22,"POS_Z":78,"ROT_X":90,"ROT_Z":0,
    "LIGHT_RANGE":180,"LIGHT_STRENGTH":.8,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD2A0",
    "LIGHT_AREA_SIZE_X":68,"LIGHT_AREA_SIZE_Z":68})
call("set_area_light_shape",save_id=key,shape="disk")
for name,pos,rng,strength,color in [
    ("cool side fill",(40,-35,40),140,.85,"#95BCFF"),
    ("warm form light",(-24,-48,32),150,1.4,"#FFD0A0"),
    ("cool edge",(20,35,51),100,1.0,"#8BAAFF")]:
    create("point_light",name,dict(zip(("POS_X","POS_Y","POS_Z"),pos))|
           {"LIGHT_RANGE":rng,"LIGHT_STRENGTH":strength,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":color})
wide=create("camera","crossing wide",{"POS_X":-6,"POS_Y":-122,"POS_Z":29,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})
close=create("camera","lantern raise medium",{"POS_X":6,"POS_Y":-96,"POS_Z":28,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})
keys(wide,[(0,{"VISIBLE":True,"POS_X":-6,"TRANSITION":"linear"}),
           (29,{"VISIBLE":True,"POS_X":5.6,"TRANSITION":"linear"}),
           (30,{"VISIBLE":True,"POS_X":6})])
keys(close,[(0,{"VISIBLE":False}),(29,{"VISIBLE":False}),(30,{"VISIBLE":False})])
call("select_timelines",save_ids=[body])
for sid in (wide,close):
    authored=call("get_timeline",save_id=sid)["keyframes"]
    assert [k["frame"] for k in authored]==[0,29,30],("unexpected camera keys",sid,authored)
authored_cut=call("set_camera_cut",camera_save_id=close,frame=30)
assert authored_cut["authored_camera_save_id"]==close and authored_cut["visible_camera_save_ids"]==[close] and not authored_cut["selection_override"],authored_cut
review_frames=tuple(range(0,60,5))
camera_references={}
framing_reviews={}
for f in sorted(set(review_frames)|{29}):
    pose(f)
    camera=wide if f<30 else close
    state=call("get_app_state")
    cut=call("get_camera_cut",frame=0 if f<29 else 29 if f==29 else 30)
    assert cut["authored_camera_save_id"]==camera and cut["visible_camera_save_ids"]==[camera] and not cut["selection_override"],(f,cut)
    assert state["active_camera_save_id"]==camera,("native evaluated camera",f,camera,state["active_camera_save_id"],state["selected_save_ids"],[(sid,call("get_timeline",save_id=sid)["values"].get("VISIBLE")) for sid in (wide,close)],cut)
    report=call("get_camera_framing",camera_save_id=camera,target_save_ids=[head,body,*feet,lantern],width=width,height=height)
    assert all(x["status"]=="in_frame" and x["safe80"] and x["optical_depth"]>0 for x in report["targets"]),(f,report)
    framing_reviews[f]={"camera_save_id":camera,"targets":report["targets"]}
    native=preview(None,f,"realistic",f"native-cut-{f:02}")
    explicit=preview(camera,f,"realistic",f"explicit-cut-{f:02}")
    assert native==explicit,("native cut pixels",f)
    camera_references[f]=explicit

references={}
reviews={}
for f in review_frames:
    camera=wide if f<30 else close
    references[f],reviews[f]=pair(f,f"movement-{f:02}",camera_references[f])
    assert reviews[f]["pass"],(f,reviews[f])
assert reviews[30]["silhouette_fraction"]>reviews[25]["silhouette_fraction"]*1.2, reviews
assert len(set(map(digest,references.values())))==12,("duplicate preview images",{f:digest(rgb) for f,rgb in references.items()})
(root/"movement-review.json").write_text(json.dumps(reviews,indent=2),encoding="utf-8")
(root/"framing-review.json").write_text(json.dumps(framing_reviews,indent=2),encoding="utf-8")

def frame20_snapshot():
    pose(20)
    app=call("get_app_state")
    assert app["timeline_marker"]==20 and app["active_camera_save_id"]==wide,app
    items={}
    for sid in (actor,*feet,*shins,lantern,wide,close):
        info=call("get_timeline",save_id=sid)
        items[sid]={"name":info.get("name",info.get("display_name")),"world_pos":info["world_pos"],
                    "values":info["values"],"keyframes":[{"frame":k["frame"],"values":k["values"]} for k in info["keyframes"]
                                                           if k["frame"] in (0,15,20,25,29,30,45)]}
    return {"active_camera":app["active_camera_save_id"],"marker":app["timeline_marker"],"timelines":items}

pre20=frame20_snapshot()
pose(30)
saved=call("project_action",action="save")
project=Path(saved["path"])
source=project.read_bytes()
persisted20={t["id"]:{"name":t.get("name"),"default_values":t.get("default_values"),"keyframes":t.get("keyframes")}
             for t in json.loads(source)["timelines"] if t.get("id") in pre20["timelines"]}
assert persisted20.keys()==pre20["timelines"].keys(),persisted20.keys()
call("project_action",action="open",path=str(project))
call("select_timelines",save_ids=[body])
post20=frame20_snapshot()
post_native20=preview(None,20,"realistic","reopened-native-20")
post_explicit20=preview(wide,20,"realistic","reopened-explicit-20")
assert post_native20==post_explicit20,"same reopened frame native and explicit camera differ"
pose(45)
assert near(world(lantern),records["45"]["lantern"])
assert call("get_app_state")["active_camera_save_id"]==close
assert preview(None,45,"realistic","reopened")==references[45]
# Image sequence explicitly requires camera_save_id; export the two shots separately.
# We prove native authored-cut previews and independent shot output, not an automatic edited video.
sequence=[]
for camera,start,end,label in ((wide,0,30,"wide"),(close,30,60,"close")):
    output=root/label
    preflight=call("render_preflight",camera_save_id=camera,start_frame=start,end_frame=end,output_path=str(output))
    assert preflight["ready"] and not preflight["blockers"] and preflight["missing_resources"]==0,preflight
    job=call("export_image_sequence",camera_save_id=camera,output_directory=str(output),
             start_frame=start,end_frame=end,width=width,height=height,fps=6,renderer="realistic",samples=4,watermark=False)
    assert job["started"] and job["total_frames"]==6,job
    status=wait_terminal(job["job_id"])
    assert status["state"]=="succeeded" and status["frames_done"]==status["total_frames"]==6,status
    files=sorted(output.glob("frame_*.png"),key=lambda p:int(p.stem.split("_")[-1]))
    assert len(files)==6
    sequence.extend(decode(p.read_bytes()) for p in files)
assert len(set(map(digest,sequence)))==12,("duplicate exported images",{5*i:digest(rgb) for i,rgb in enumerate(sequence)})
assert len(sequence)==len(references)==12
def pixel_differences(a,b):
    pixels=[i//3 for i in range(0,len(a),3) if a[i:i+3]!=b[i:i+3]]
    return {"count":len(pixels),"max_channel_delta":max(abs(x-y) for x,y in zip(a,b)),
            "examples":[{"xy":[p%width,p//width],"first":list(a[3*p:3*p+3]),"second":list(b[3*p:3*p+3])}
                        for p in pixels[:20]]}
diagnostic20={"before":pre20,"persisted":persisted20,"after":post20,
              "presave_native_vs_explicit":pixel_differences(decode((root/"native-cut-20.png").read_bytes()),references[20]),
              "presave_restored_vs_explicit":pixel_differences(decode((root/"movement-20-restored.png").read_bytes()),references[20]),
              "presave_vs_reopened":pixel_differences(references[20],post_explicit20),
              "reopened_native_vs_explicit":pixel_differences(post_native20,post_explicit20),
              "reopened_vs_export":pixel_differences(post_explicit20,sequence[4]),
              "presave_vs_export":pixel_differences(references[20],sequence[4]),
              "all_export_differences":{f:pixel_differences(rgb,sequence[f//5]) for f,rgb in references.items()}}
(root/"frame20-reopen-diagnostic.json").write_text(json.dumps(diagnostic20,indent=2),encoding="utf-8")
print("frame20 diagnostic",json.dumps({k:v for k,v in diagnostic20.items() if k not in ("before","persisted","after")}),flush=True)
assert all(sequence[f//5]==rgb for f,rgb in references.items())
write_png(root/"contact-sheet.png",width*4,height*3,
          [b"".join(sequence[g*4+i][y*width*3:(y+1)*width*3] for i in range(4))
           for g in range(3) for y in range(height)])
assert project.read_bytes()==source
(root/"manifest.json").write_text(json.dumps({"frames":12,"fps":6,"motion":records,"reviews":reviews,"framing":framing_reviews,
      "elapsed_seconds":time.monotonic()-start_time,"trace":trace},indent=2),encoding="utf-8")
print("native two-shot movement planted feet articulated lantern and exact shot exports passed",
      json.dumps({"frames":12,"reviews":reviews}),flush=True)
