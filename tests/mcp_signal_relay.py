import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native three-shot signal operator")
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
    values={k:round(v,4) if isinstance(v,float) and k in ("POS_X","POS_Y","POS_Z") else v for k,v in values.items()}
    return call("create_object",type=kind,name=name,values=values)["save_id"]


def keys(target,rows):
    for frame,values in rows:
        values={k:round(v,4) if isinstance(v,float) and k in ("POS_X","POS_Y","POS_Z") else v for k,v in values.items()}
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
call("project_action",action="new",name="Signal relay",folder=str(root/"project"))
call("set_playback",tempo=30,marker=0,playing=False)
call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#43495A",
     sky_color="#111C2B",ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1)
block("relay floor",(0,0,-2),(18,18,.25),"#354050")
block("north wall",(0,70,36),(18,.35,6),"#293B52")
block("east wall",(84,0,36),(.35,18,6),"#29384D")
for x in (-55,-25,25,55):
    block("north buttress",(x,63,27),(.45,.8,4),"#4B5D73")
for y in (-36,-12,12,36):
    block("east buttress",(77,y,27),(.8,.45,4),"#43566C")
for y in (-34,-12,12,34):
    block("floor rail",(0,y,0),(10,.028,.035),"#667383")
for x in (-70,70):
    block("foreground side frame",(x,-48,19),(.45,.55,3.2),"#182638")
# Layered set, not a single backdrop: distant elevated signal array.
for x,h in ((-32,20),(-22,30),(38,24),(48,38)):
    block("remote equipment",(x,48,h/2),(0.48,.6,h/16),"#3F5368")
    block("equipment cap",(x,48,h),(.65,.7,.13),"#7590A7")

actor=create("folder","relay operator",{"POS_X":-6})
subject=[]
body=part("operator coat",actor,(0,0,27),(1.02,.63,1.15),"#A14D32")
part("operator chest strap",actor,(0,-5.4,29),(.85,.08,.17),"#D5AD72")
part("operator collar",actor,(0,0,36),(.56,.43,.23),"#223849")
head_ctrl=child("folder","helmet attitude",actor,{"POS_Z":42})
head=part("operator helmet",head_ctrl,(0,0,2),(.86,.82,.82),"#829B9D")
part("operator visor",head_ctrl,(0,-6.2,3),(.74,.09,.28),"#20364C")
for x in (-3.2,3.2):
    part("operator eye",head_ctrl,(x,-7,3),(.15,.07,.12),"#B4E2DD")
feet=[]
for x in (-5,5):
    feet.append(part("operator boot",actor,(x,-1,3),(.51,.63,.25),"#263446"))
    part("operator trouser",actor,(x,0,12),(.45,.45,1),"#315F78")
shoulder=child("folder","reach pivot",actor,{"POS_X":11,"POS_Z":35})
part("operator right sleeve",shoulder,(0,0,-6),(.37,.43,.9),"#93462F")
hand=part("operator right glove",shoulder,(0,-4,-15),(.37,.38,.4),"#CCB28A")
other=child("folder","counterbalance pivot",actor,{"POS_X":-11,"POS_Z":35})
part("operator left sleeve",other,(0,0,-7),(.36,.43,.87),"#A7613C")
part("operator left glove",other,(0,0,-15),(.35,.37,.39),"#D4B78A")
keys(head_ctrl,[(0,{"ROT_Z":-15,"ROT_X":-3,"TRANSITION":"linear"}),(15,{"ROT_Z":22,"ROT_X":8,"TRANSITION":"linear"}),
                (25,{"ROT_Z":34,"ROT_X":12,"TRANSITION":"linear"}),(35,{"ROT_Z":15,"ROT_X":-5,"TRANSITION":"linear"}),
                (45,{"ROT_Z":-15,"ROT_X":-8,"TRANSITION":"linear"}),(60,{"ROT_Z":5,"ROT_X":2})])
keys(shoulder,[(0,{"ROT_X":0,"TRANSITION":"linear"}),(15,{"ROT_X":-18,"TRANSITION":"linear"}),
              (25,{"ROT_X":-66,"POS_Z":38,"TRANSITION":"linear"}),(35,{"ROT_X":-50,"POS_Z":37,"TRANSITION":"linear"}),
              (45,{"ROT_X":-20,"POS_Z":35,"TRANSITION":"linear"}),(60,{"ROT_X":0,"POS_Z":35})])
keys(other,[(0,{"ROT_X":8,"TRANSITION":"linear"}),(25,{"ROT_X":-8,"TRANSITION":"linear"}),(60,{"ROT_X":4})])
motion={}
for f in (0,10,20,25,30,40,50,60):
    pose(f)
    motion[str(f)]={"hand":world(hand),"feet":[world(sid) for sid in feet],"head":world(head)}
assert all(all(near(v["feet"][i],motion["0"]["feet"][i]) for i in range(2)) for v in motion.values()),motion
assert motion["25"]["hand"][2]>motion["0"]["hand"][2]+6,motion
assert motion["50"]["hand"][2]<motion["25"]["hand"][2]-3,motion
touch=motion["25"]["hand"]
pose(0)
bx,by,bz=touch[0]+4,touch[1],touch[2]
block("relay console pedestal",(bx+8,by+3,12),(.7,.9,1.5),"#34485C")
block("relay console",(bx+7,by+3,bz-2),(1.08,.85,.4),"#51687B")
button=block("relay activation button",(bx,by,bz),(.22,.35,.28),"#863C31")
keys(button,[(0,{"RGB_MUL":"#863C31","TRANSITION":"linear"}),(25,{"RGB_MUL":"#863C31","TRANSITION":"linear"}),
             (30,{"RGB_MUL":"#E9D883","TRANSITION":"linear"}),(60,{"RGB_MUL":"#E9D883"})])
block("relay beacon stem",(bx+10,by+3,36),(.28,.28,1.2),"#283B4E")
beacon=block("relay beacon lens",(bx+10,by+3,46),(.67,.67,.52),"#675541")
keys(beacon,[(0,{"RGB_MUL":"#675541","TRANSITION":"linear"}),(25,{"RGB_MUL":"#675541","TRANSITION":"linear"}),
             (30,{"RGB_MUL":"#E7B768","TRANSITION":"linear"}),(60,{"RGB_MUL":"#E7B768"})])
signal=create("point_light","activated relay practical",{"POS_X":bx+10,"POS_Y":by-2,"POS_Z":48,
    "LIGHT_RANGE":95,"LIGHT_STRENGTH":0,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFC783"})
keys(signal,[(0,{"LIGHT_STRENGTH":0,"TRANSITION":"linear"}),(25,{"LIGHT_STRENGTH":0,"TRANSITION":"linear"}),
             (30,{"LIGHT_STRENGTH":1.8,"TRANSITION":"linear"}),(45,{"LIGHT_STRENGTH":1.8,"TRANSITION":"linear"}),(60,{"LIGHT_STRENGTH":1.8})])
key=create("area_light","cool skylight",{"POS_X":-36,"POS_Y":-26,"POS_Z":78,"ROT_X":90,"ROT_Z":0,
    "LIGHT_RANGE":180,"LIGHT_STRENGTH":.8,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#B8D5FF",
    "LIGHT_AREA_SIZE_X":75,"LIGHT_AREA_SIZE_Z":75})
call("set_area_light_shape",save_id=key,shape="disk")
for name,pos,rng,strength,color in [
    ("warm operator key",(-28,-48,36),140,1.25,"#FFD3AC"),
    ("cool reflected wall",(40,-30,43),145,.7,"#A4C8FF"),
    ("cool rear separation",(20,34,50),105,1.05,"#839DFF")]:
    create("point_light",name,dict(zip(("POS_X","POS_Y","POS_Z"),pos))|
           {"LIGHT_RANGE":rng,"LIGHT_STRENGTH":strength,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":color})
# Native camera rotations, all on the visible side of the acting axis.
cameras=[]
cut_frames=(0,20,40)
for index,(name,yaw,distance,z,fov) in enumerate((
    ("establishing",18,142,31,45),("reach detail",43,116,32,45),("response", -31,116,33,45))):
    rad=math.radians(yaw)
    def at(d):
        return {"POS_X":4-d*math.sin(rad),"POS_Y":-d*math.cos(rad),"POS_Z":z,"ROT_X":0,"ROT_Y":0,"ROT_Z":yaw,"CAM_FOV":fov}
    begin=cut_frames[index]
    stop=begin+20
    sid=create("camera",name,at(distance)|{"VISIBLE":index==0})
    cameras.append(sid)
    authored=[]
    for f in (0,19,20,39,40,60):
        t=max(0,min(1,(f-begin)/20))
        vis=begin<=f<stop or index==2 and f==60
        authored.append((f,at(distance-6*t)|{"VISIBLE":vis,"TRANSITION":"linear"}))
    keys(sid,authored)
call("select_timelines",save_ids=[body])
for index,f in ((1,20),(2,40)):
    cut=call("set_camera_cut",camera_save_id=cameras[index],frame=f)
    assert cut["authored_camera_save_id"]==cameras[index] and cut["visible_camera_save_ids"]==[cameras[index]] and not cut["selection_override"],cut
assert [18,43,-31]==[int(inspect(sid)["keyframes"][0]["values"]["ROT_Z"]) for sid in cameras]
references={}
reviews={}
for f in (0,15,20,25,35,40,50,55):
    pose(f)
    idx=min(f//20,2)
    camera=cameras[idx]
    state=call("get_app_state")
    assert state["active_camera_save_id"]==camera,(f,state["active_camera_save_id"],camera)
    framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=[head,body,*feet],width=width,height=height)
    assert all(x["status"]=="in_frame" and x["safe80"] and x["optical_depth"]>0 for x in framing["targets"]),(f,framing)
    references[f],reviews[f]=pair(f,f"relay-{f:02}")
    assert reviews[f]["pass"],(f,reviews[f])
    assert preview(None,f,"realistic",f"cut-{f:02}")==references[f],f
assert len(set(map(digest,references.values())))==len(references)
# Demonstrate actual new light contribution, not just an authored strength.
pose(45)
camera=cameras[2]
lit=preview(camera,45,"realistic","practical-on")
call("set_timeline_values",save_id=signal,frame=45,values={"LIGHT_STRENGTH":0})
dark=preview(camera,45,"realistic","practical-off")
call("set_timeline_values",save_id=signal,frame=45,values={"LIGHT_STRENGTH":1.8})
assert preview(camera,45,"realistic","practical-restored")==lit
lighting=delta(lit,dark)
assert lighting["pixels"]>width*height*.005,lighting
pose(25)
assert math.dist(world(hand),world(button))<5,("reach gap",world(hand),world(button))
pose(0)
assert math.dist(world(hand),world(button))>7,("idle gap",world(hand),world(button))
(root/"motion-review.json").write_text(json.dumps({"motion":motion,"lighting":lighting,"angles":[18,43,-31],"reviews":reviews},indent=2),encoding="utf-8")
saved=call("project_action",action="save")
project=Path(saved["path"])
source=project.read_bytes()
call("project_action",action="open",path=str(project))
call("select_timelines",save_ids=[body])
for f in (15,25,50):
    pose(f)
    camera=cameras[min(f//20,2)]
    assert call("get_app_state")["active_camera_save_id"]==camera,(f,camera)
    reopened=preview(None,f,"realistic",f"reopened-{f}")
    assert preview(camera,f,"realistic",f"reopened-explicit-{f}")==reopened,f
    assert reopened==references[f],(f,digest(reopened),digest(references[f]),sum(reopened[i]!=references[f][i] for i in range(len(reopened))))
sequence=[]
for index,(camera,start,end) in enumerate(zip(cameras,(0,20,40),(20,40,60))):
    output=root/f"shot-{index+1}"
    preflight=call("render_preflight",camera_save_id=camera,start_frame=start,end_frame=end,output_path=str(output))
    assert preflight["ready"] and not preflight["blockers"] and preflight["missing_resources"]==0,preflight
    job=call("export_image_sequence",camera_save_id=camera,output_directory=str(output),
             start_frame=start,end_frame=end,width=width,height=height,fps=6,renderer="realistic",samples=4,watermark=False)
    assert job["started"] and job["total_frames"]==4,job
    status=wait_terminal(job["job_id"])
    assert status["state"]=="succeeded" and status["frames_done"]==status["total_frames"]==4,status
    files=sorted(output.glob("frame_*.png"),key=lambda p:int(p.stem.split("_")[-1]))
    assert len(files)==4
    sequence.extend(decode(p.read_bytes()) for p in files)
assert len(set(map(digest,sequence)))==12,("duplicate frames",{i:digest(rgb) for i,rgb in enumerate(sequence)})
assert all(sequence[f//5]==rgb for f,rgb in references.items())
write_png(root/"contact-sheet.png",width*4,height*3,
          [b"".join(sequence[g*4+i][y*width*3:(y+1)*width*3] for i in range(4))
           for g in range(3) for y in range(height)])
assert project.read_bytes()==source
(root/"manifest.json").write_text(json.dumps({"frames":12,"fps":6,"motion":motion,"reviews":reviews,"lighting":lighting,
    "camera_yaws":[18,43,-31],"elapsed_seconds":time.monotonic()-start_time,"trace":trace},indent=2),encoding="utf-8")
print("native signal relay three-shot acting practical lighting and exact shot exports passed",json.dumps({"frames":12,"lighting":lighting,"reviews":reviews}),flush=True)
