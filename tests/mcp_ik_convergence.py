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

parser=argparse.ArgumentParser(description="native two-link IK convergence")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
parser.add_argument("--baseline-review",type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
width,height=384,216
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
            assert all(x==255 for x in row[3::4]), ("nonopaque beauty",y)
            for x in range(0,stride,4):
                rgb.extend(row[x:x+3])
        else:
            rgb.extend(row)
        prev=row
    assert len(rgb)==width*height*3
    assert len(set(zip(rgb[::3],rgb[1::3],rgb[2::3])))>16, "constant or nearly constant beauty"
    return bytes(rgb)



def write_png(path,w,h,rows):
    def chunk(kind,data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
    path.write_bytes(bytes.fromhex("89504e470d0a1a0a")+chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,2,0,0,0))+
                     chunk(b"IDAT",zlib.compress(b"".join(b"\0"+row for row in rows)))+chunk(b"IEND",b""))



def digest(data):
    return hashlib.sha256(data).hexdigest()


def changed(a,b):
    assert len(a)==len(b)==width*height*3
    return sum(a[i:i+3]!=b[i:i+3] for i in range(0,len(a),3))


def xyz(v):
    return dict(zip(("POS_X","POS_Y","POS_Z"),v))


def add(a,b):
    return [x+y for x,y in zip(a,b)]


def sub(a,b):
    return [x-y for x,y in zip(a,b)]


def dot(a,b):
    return sum(x*y for x,y in zip(a,b))


def unit(v):
    n=math.sqrt(dot(v,v))
    assert n>1e-5,v
    return [x/n for x in v]


def persisted_number(value):
    if type(value) is not float:
        return value
    rounded=float(f"{value:.5f}")
    return 0.0 if rounded==0 else rounded


def canonical(values):
    return {key:persisted_number(value) for key,value in values.items()}


def create(kind,name,values,parent=None):
    args={"type":kind,"name":name,"values":canonical(values)}
    if parent is not None:
        args["parent_save_id"]=parent
    return call("create_object",**args)["save_id"]


def block(name,pos,scale,color,parent=None):
    sid=create("cube",name,xyz(pos)|dict(zip(("SCA_X","SCA_Y","SCA_Z"),scale))|{"RGB_MUL":color,"ROUGHNESS":.72},parent)
    pivot=call("set_rotation_pivot",save_id=sid,position=[0,0,0],enabled=True)
    assert pivot["enabled"] and pivot["effective_position"]==[0,0,0],(name,pivot)
    return sid


def controller(name,pos,parent=None):
    return create("controller",name,xyz(pos),parent)


def pose(f):
    call("set_playback",marker=f,playing=False)


def world(sid):
    return call("get_timeline",save_id=sid)["world_pos"]


def key(sid,f,values):
    call("set_timeline_values",save_id=sid,frame=f,values=canonical(values)|{"TRANSITION":"linear"})


def aim(camera,f,pos,target):
    call("camera_look_at",save_id=camera,frame=f,pos=[persisted_number(x) for x in pos],
         target=[persisted_number(x) for x in target])
    row=next(k for k in call("get_timeline",save_id=camera)["keyframes"] if k["frame"]==f)
    rotation={k:v for k,v in row["values"].items() if k in ("ROT_X","ROT_Y","ROT_Z")}
    rounded=canonical(rotation)
    if rounded!=rotation:
        key(camera,f,rounded)
    actual=next(k for k in call("get_timeline",save_id=camera)["keyframes"] if k["frame"]==f)
    assert {k:v for k,v in actual["values"].items() if k in ("ROT_X","ROT_Y","ROT_Z")}==rounded,(camera,f,actual,rounded)


def check_authored_precision():
    rows=call("list_timelines")["timelines"]
    ids=[row["save_id"] for row in rows]
    count=0
    for start in range(0,len(ids),32):
        details=call("get_timelines",save_ids=ids[start:start+32],include_keyframes=True,include_children=False)["timelines"]
        for row in details:
            values=[(keyframe["frame"],keyframe["values"]) for keyframe in row["keyframes"]]
            if not row["animated"]:
                values.append(("static",row["values"]))
            for frame,fields in values:
                for name,value in fields.items():
                    if type(value) is float:
                        assert value==persisted_number(value),("noncanonical authored value",row["save_id"],frame,name,value)
                        count+=1
    print(f"native relay authored numeric precision verified {count} finite decimal fields",flush=True)
    return count


def path(sid,rows):
    for f,p in rows:
        key(sid,f,xyz(p))


def part_ids(rig):
    original=call("capture_pose",save_id=rig)["pose"]
    assert original["model"]=="human" and all(name in original["parts"] for name in ("head","body","left_arm","right_arm","left_leg","right_leg")),original
    ids=call("mirror_pose",save_id=rig,pose=original)["part_save_ids"]
    return original,ids


def state():
    app=call("get_app_state")
    return app,call("list_timelines"),Path(app["project_file"]).read_bytes()


def preview(camera,f,label,mode="realistic"):
    before=state()
    args={"camera_save_id":camera,"frame":f,"renderer":mode,"width":width,"height":height,
          "tone_histogram":True,"scopes":True}
    if mode=="realistic":
        args["samples"]=4
    result=call("render_camera_frame",raw=True,**args)
    meta=json.loads(result["content"][0]["text"])
    assert meta["camera_save_id"]==camera and meta["frame"]==f and (meta["width"],meta["height"])==(width,height),meta
    data=base64.b64decode(result["content"][1]["data"],validate=True)
    assert len(data)==meta["bytes"] and meta["tone_histogram"]["opaque_pixels"]==width*height,meta
    pixels=decode(data)
    (root/(label+".png")).write_bytes(data)
    assert state()==before,("preview mutated scene",label)
    return pixels,{"frame":f,"camera":camera,"renderer":mode,"sha256":digest(data),"rgb_sha256":digest(pixels),
                   "visible_pixels":meta["tone_histogram"]["visible_pixels"],"waveform":meta["scopes"]["waveform"]}


def wait(job):
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        status=call("get_export_status",job_id=job)
        if status["state"] not in ("starting","running"):
            return status
        time.sleep(.1)
    raise AssertionError(("export timeout",job))


assert call("get_app_state")["assets_ready"]


def scene(name):
    call("project_action",action="new",name=name,folder=str(root/name))
    call("set_playback",tempo=24,marker=0,playing=False)
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#8492A2",
         sky_color="#172536",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,brightness=1)
    actor=create("character","courier",{"RGB_MUL":"#FFE3B5"})
    original,parts=part_ids(actor)
    head=parts["head"]
    eye=controller("eye-line origin",[0,0,5],head)
    front=controller("head forward",[0,4,5],head)
    legs=[parts["left_leg"],parts["right_leg"]]
    feet=[controller("model base sole "+name,[0,0,-6],part) for name,part in zip(("left","right"),legs)]
    pose(0)
    neutral=[world(sid) for sid in feet]
    assert all(abs(pos[2])<1e-5 for pos in neutral),neutral
    assert math.dist(neutral[0],neutral[1])>3,neutral
    assert dot(unit(sub(world(front),world(eye))),[0,1,0])>.95,(world(front),world(eye))
    block("slate walkway",(0,8,-2),(6,8,.25),"#3E4C5A")
    for x in (-12,12):
        block("walkway seam",(x,8,.03),(.035,6,.006),"#63788B")
    block("destination marker",(0,24,.25),(.55,.025,.03),"#D9AC64")
    block("back wall",(30,8,24),(.4,9,4),"#304255")
    for y in (-22,36):
        block("checkpoint pillar",(23,y,18),(.7,.7,2.25),"#43576A")
    lamp=create("area_light","soft overhead practical",{"POS_X":-16,"POS_Y":-8,"POS_Z":58,"ROT_X":90,
        "LIGHT_RANGE":140,"LIGHT_STRENGTH":.27,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD5A8",
        "LIGHT_AREA_SIZE_X":32,"LIGHT_AREA_SIZE_Z":32})
    call("set_area_light_shape",save_id=lamp,shape="disk")
    for name,p,col,power in (("warm key",[-26,-18,38],"#FFD4AD",1.4),
                             ("cool fill",[-24,30,28],"#9DBDFF",.55),
                             ("warm rim",[12,18,42],"#F4C38D",1.0)):
        create("point_light",name,xyz(p)|{"LIGHT_RANGE":120,"LIGHT_COLOR":col,"LIGHT_STRENGTH":power,"LIGHT_VOLUME_STRENGTH":0})
    camera=create("camera","walk profile",{"CAM_FOV":42})
    for f in (0,20,36):
        aim(camera,f,[-62,-4,23],[0,8,16])
    call("select_timelines",save_ids=[actor])
    pose(0)
    return actor,parts,legs,feet,eye,camera,neutral


def frame_record(f,actor,legs,feet):
    pose(f)
    return {"frame":f,"root":world(actor),"hips":[world(sid) for sid in legs],
            "soles":[world(sid) for sid in feet]}


def contact_windows(records):
    windows=[]
    for name,foot,start,end in (("right initial support intent",1,0,5),
                                 ("left middle support intent",0,5,15),
                                 ("right closing support intent",1,15,20)):
        points=[row["soles"][foot] for row in records if start<=row["frame"]<=end]
        origin=points[0]
        windows.append({"name":name,"foot":foot,"start":start,"end":end,"sample_count":len(points),
                        "max_xy_drift_from_first":max(math.dist(p[:2],origin[:2]) for p in points),
                        "max_abs_z":max(abs(p[2]) for p in points),
                        "min_z":min(p[2] for p in points),"max_z":max(p[2] for p in points),
                        "within_ground_band_count":sum(abs(p[2])<=.1 for p in points)})
    return windows


def save():
    count=check_authored_precision()
    assert count>0
    assert call("project_action",action="save")["saved"]
    return Path(call("get_app_state")["project_file"]),count


def take_frames(camera,frames,label,eye,feet):
    images={}
    framing={}
    for f in frames:
        pose(f)
        before=state()
        framing[f]=call("get_camera_framing",camera_save_id=camera,target_save_ids=[eye]+feet,width=width,height=height)
        assert all(p["status"]=="in_frame" and p["safe90"] for p in framing[f]["targets"]),(f,framing[f])
        assert state()==before
        images[f],_=preview(camera,f,f"{label}-{f:02d}")
        repeat,_=preview(camera,f,f"{label}-repeat-{f:02d}")
        assert repeat==images[f],("repeat mismatch",label,f)
    return images,framing


def make_sheet(images,frames,label):
    rows=[]
    for start in range(0,len(frames),3):
        for y in range(height):
            rows.append(b"".join(images[f][y*width*3:(y+1)*width*3] for f in frames[start:start+3]))
    write_png(root/(label+".png"),width*3,height*(len(frames)//3),rows)


def verify_reopen(path,source,actor,camera,frames,images,legs,feet,records,label):
    assert path.read_bytes()==source
    assert call("project_action",action="open",path=str(path))["loaded"]
    call("select_timelines",save_ids=[actor])
    for f in frames:
        actual=frame_record(f,actor,legs,feet)
        expected=next(row for row in records if row["frame"]==f)
        assert math.dist(actual["root"],expected["root"])<1e-5,(f,actual,expected)
        assert all(math.dist(a,b)<1e-5 for channel in ("hips","soles") for a,b in zip(actual[channel],expected[channel])),(f,actual,expected)
        image,_=preview(camera,f,f"{label}-reopened-{f:02d}")
        repeat,_=preview(camera,f,f"{label}-reopened-repeat-{f:02d}")
        assert image==images[f] and repeat==image,("reopen pixels",label,f)
    assert path.read_bytes()==source



actor,parts,legs,feet,eye,camera,neutral=scene("ik-convergence")
capabilities=[call("configure_ik",save_id=sid) for sid in legs]
assert all(row["ik_supported"] for row in capabilities),capabilities
cases=[
    {"frame":0,"name":"near_extension","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":5,"name":"near_extension_reverse_pole","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[.1,-6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":10,"name":"converged_deeper","root_z":-2,"target_offset":[0,0,-10],"pole_offset":[.1,6,-4],"blend":1,"angle":0,"yaw":0},
    {"frame":15,"name":"unreachable","root_z":-.25,"target_offset":[0,4,-11.75],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":20,"name":"exact_extension","root_z":-.25,"target_offset":[0,0,-12],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":25,"name":"partial_blend","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[.1,6,-6],"blend":.5,"angle":0,"yaw":0},
    {"frame":30,"name":"zero_blend","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[.1,6,-6],"blend":0,"angle":0,"yaw":0},
    {"frame":35,"name":"collinear_pole","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[0,0,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":40,"name":"near_extension_yaw","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":90},
    {"frame":45,"name":"near_extension_angle","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[.1,6,-6],"blend":1,"angle":90,"yaw":0},
    {"frame":50,"name":"converged_angle","root_z":-2,"target_offset":[0,0,-10],"pole_offset":[.1,6,-4],"blend":1,"angle":90,"yaw":0},
    {"frame":55,"name":"nonuniform_guard","root_z":-.25,"target_offset":[0,0,-11.75],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0,"scale_x":1.5},
    {"frame":60,"name":"no_pole_off_axis_positive","root_z":-.25,"target_offset":[0,.25,-11.74734],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":65,"name":"no_pole_off_axis_negative","root_z":-.25,"target_offset":[0,-.25,-11.74734],"pole_offset":[.1,-6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":70,"name":"no_pole_off_axis_deeper","root_z":-2,"target_offset":[0,3,-10],"pole_offset":[.1,6,-4],"blend":1,"angle":0,"yaw":0},
    {"frame":75,"name":"precision_reach_11865","root_z":-.135,"target_offset":[0,0,-11.865],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":80,"name":"precision_reach_1189375","root_z":-.10625,"target_offset":[0,0,-11.89375],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":85,"name":"precision_reach_1197042","root_z":-.02958,"target_offset":[0,0,-11.97042],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
    {"frame":90,"name":"precision_reach_1198","root_z":-.02,"target_offset":[0,0,-11.98],"pole_offset":[.1,6,-6],"blend":1,"angle":0,"yaw":0},
]
new_cases={"no_pole_off_axis_positive","no_pole_off_axis_negative","no_pole_off_axis_deeper"}
precision_cases={c["name"] for c in cases if c["name"].startswith("precision_reach_")}
for c in cases:
    key(actor,c["frame"],{"POS_Z":c["root_z"],"ROT_Z":c["yaw"],"SCA_X":c.get("scale_x",1)})
target_ids=[controller("native endpoint target "+str(i),p) for i,p in enumerate(neutral)]
pole=controller("native pole",[neutral[0][0]+.1,6,6])
for c in cases:
    f=c["frame"]
    pose(f)
    hips=[world(sid) for sid in legs]
    c["hip_reference"]=hips
    if c["blend"]==0 or c["name"] in new_cases:
        c["sole_reference"]=[world(sid) for sid in feet]
    for i,hip in enumerate(hips):
        key(target_ids[i],f,xyz(add(hip,c["target_offset"])))
    key(pole,f,xyz(add(hips[0],c["pole_offset"])))
zero_case=next(c for c in cases if c["blend"]==0)
pose(zero_case["frame"])
save()
zero_reference_image,_=preview(camera,zero_case["frame"],"solver-zero-reference")
pose(0)
for i,leg in enumerate(legs):
    args={"save_id":leg,"frame":0,"ik_target_save_id":target_ids[i],"ik_blend":1,"ik_angle_offset":0}
    if i==0:
        args["ik_pole_save_id"]=pole
    r=call("configure_ik",**args)
    assert r["ik_supported"] and r["ik_modifier_save_id"],r
    for c in cases[1:]:
        r=call("configure_ik",save_id=leg,frame=c["frame"],ik_blend=c["blend"],ik_angle_offset=c["angle"] if i==0 else 0)
        assert r["ik_modifier_save_id"],r
call("select_timelines",save_ids=[actor])
pose(0)
project,numeric=save()
source=project.read_bytes()


def sample(c):
    f=c["frame"]
    row=frame_record(f,actor,legs,feet)
    row["name"]=c["name"]
    row["native"]=[]
    for i,leg in enumerate(legs):
        details=call("configure_ik",save_id=leg)
        joints=details["ik_solved_joints_world"]
        target=world(target_ids[i])
        assert details["ik_target_save_id"]==target_ids[i] and details["ik_pole_save_id"]==(pole if i==0 else None),details
        assert details["ik_blend"]==c["blend"] and details["ik_angle_offset"]==(c["angle"] if i==0 else 0),details
        if c["blend"]==0:
            assert joints==[] and row["soles"][i]==c["sole_reference"][i],(c,i,row,details)
            assert row["hips"][i]==c["hip_reference"][i],(c,i,row)
            row["native"].append({"info":details,"target":target,"pole":world(pole) if i==0 else None,
                                  "endpoint_error":None,"sole_endpoint_error":None,
                                  "sole_blend_prediction":c["sole_reference"][i],"sole_blend_prediction_error":0,
                                  "lengths":[],"hip_target_distance":math.dist(row["hips"][i],target)})
            continue
        assert len(joints)==3 and all(len(p)==3 and all(math.isfinite(v) for v in p) for p in joints),details
        assert math.dist(joints[0],c["hip_reference"][i])<1e-5,(c,i,joints)
        residual=math.dist(row["soles"][i],joints[2])
        lengths=[math.dist(joints[0],joints[1]),math.dist(joints[1],joints[2])]
        assert all(abs(length-6)<1e-5 for length in lengths),(c,i,lengths,joints)
        if c["blend"]==1:
            predicted=joints[2]
            assert residual<1e-5,(c,i,row,joints)
        else:
            upper=unit(sub(joints[1],joints[0]))
            lower=unit(sub(joints[2],joints[1]))
            cosine=max(-1,min(1,dot(upper,lower)))
            radial=sub(lower,[v*cosine for v in upper])
            radial_length=math.sqrt(dot(radial,radial))
            angle=math.atan2(radial_length,cosine)*c["blend"]
            if radial_length<=1e-12:
                assert cosine>0,(c,i,joints)
                direction=upper
            else:
                direction=add([v*math.cos(angle) for v in upper],
                              [v*math.sin(angle)/radial_length for v in radial])
            predicted=add(joints[1],[v*lengths[1] for v in direction])
        prediction_error=math.dist(row["soles"][i],predicted)
        assert prediction_error<1e-5,(c,i,row,joints,predicted,prediction_error)
        row["native"].append({"info":details,"target":target,"pole":world(pole) if i==0 else None,
                              "endpoint_error":math.dist(joints[2],target),"sole_endpoint_error":residual,
                              "sole_blend_prediction":predicted,"sole_blend_prediction_error":prediction_error,
                              "lengths":lengths,"hip_target_distance":math.dist(joints[0],target)})
    return row


records=[sample(c) for c in cases]
by_name={r["name"]:r for r in records}
legacy={}
if opts.baseline_review is not None:
    baseline=json.loads(opts.baseline_review.resolve(strict=True).read_text(encoding="utf-8"))
    for row in baseline["records"]:
        legacy[row["name"]]={"frame":row["frame"],"root":row["root"],
            "legs":[{"target":n["target"],"pole":n["pole"],"joints":n["info"]["ik_solved_joints_world"],
                     "sole":row["soles"][i],"endpoint_error":n["endpoint_error"],
                     "sole_endpoint_error":n["sole_endpoint_error"]} for i,n in enumerate(row["native"])],
            "rgb_sha256":baseline["rgb_sha256"][str(row["frame"])]}
    assert set(legacy)==set(by_name)-({"nonuniform_guard"}|new_cases|precision_cases),legacy

improved={"near_extension","near_extension_reverse_pole","near_extension_yaw","near_extension_angle"}


def cross(a,b):
    return [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]]


def radial(v,axis):
    return sub(v,[component*dot(v,axis) for component in axis])


def compare_legacy(name,row):
    old=legacy[name]
    assert row["root"]==old["root"],(name,row,old)
    for i,n in enumerate(row["native"]):
        prev=old["legs"][i]
        assert n["target"]==prev["target"] and n["pole"]==prev["pole"],(name,i,n,prev)
        if name!="zero_blend" and not (name in improved and i==0):
            assert n["info"]["ik_solved_joints_world"]==prev["joints"] and row["soles"][i]==prev["sole"],(name,i,n,prev,row["soles"][i])
            assert n["endpoint_error"]==prev["endpoint_error"] and n["sole_endpoint_error"]==prev["sole_endpoint_error"],(name,i,n,prev)


for name,row in by_name.items():
    if name in legacy:
        compare_legacy(name,row)
for name in improved:
    row=by_name[name]
    n=row["native"][0]
    assert 11.7<n["hip_target_distance"]<12 and n["endpoint_error"]<1e-8,(name,n)
    assert .2<row["native"][1]["endpoint_error"]<.3,(name,row["native"][1])
    if name in legacy:
        prev=legacy[name]["legs"][0]
        assert prev["endpoint_error"]>.2,(name,prev)
    p0,p1,p2=n["info"]["ik_solved_joints_world"]
    axis=unit(sub(p2,p0))
    knee=unit(radial(sub(p1,p0),axis))
    pole_direction=unit(radial(sub(n["pole"],p0),axis))
    angle=math.radians(n["info"]["ik_angle_offset"])
    expected=add([v*math.cos(angle) for v in pole_direction],[v*math.sin(angle) for v in cross(axis,pole_direction)])
    assert dot(knee,expected)>.999,(name,knee,expected,n)
    assert math.sqrt(dot(radial(sub(p1,p0),axis),radial(sub(p1,p0),axis)))>.5,(name,p1,p0,p2)
    if name in legacy:
        assert math.dist(p1,prev["joints"][1])>.5,(name,p1,prev)
for name in sorted(precision_cases):
    row=by_name[name]
    n=row["native"][0]
    assert 11.85<n["hip_target_distance"]<12 and n["endpoint_error"]<1e-8,(name,n)
    assert math.dist(row["soles"][0],n["target"])<1e-8,(name,row)
    assert all(abs(length-6)<1e-8 for length in n["lengths"]),(name,n)
    p0,p1,p2=n["info"]["ik_solved_joints_world"]
    axis=unit(sub(p2,p0))
    knee=unit(radial(sub(p1,p0),axis))
    direction=unit(radial(sub(n["pole"],p0),axis))
    assert dot(knee,direction)>.999,(name,knee,direction)
for name in ("converged_deeper","converged_angle"):
    assert all(n["endpoint_error"]<.005 for n in by_name[name]["native"]),(name,by_name[name])
for name in ("partial_blend","collinear_pole"):
    assert all(.2<n["endpoint_error"]<.3 for n in by_name[name]["native"]),(name,by_name[name])
for name in ("near_extension_reverse_pole","near_extension_angle"):
    actual=by_name[name]
    reference=by_name["near_extension"]
    assert actual["native"][1]==reference["native"][1] and actual["soles"][1]==reference["soles"][1],(name,actual,reference)
for n in by_name["unreachable"]["native"]:
    assert n["hip_target_distance"]>12 and abs(n["endpoint_error"]-(n["hip_target_distance"]-12))<1e-5,n
for n in by_name["exact_extension"]["native"]:
    assert abs(n["hip_target_distance"]-12)<1e-5 and n["endpoint_error"]<.005,n
for n in by_name["nonuniform_guard"]["native"]:
    assert 11.7<n["hip_target_distance"]<12 and .2<n["endpoint_error"]<.3,n

frames=[c["frame"] for c in cases]
images,framing=take_frames(camera,frames,"solver",eye,feet)
assert images[zero_case["frame"]]==zero_reference_image,"zero IK influence changed native no-target render"
assert images[0]!=images[5] and images[0]!=images[45] and images[10]!=images[50],("native pole direction did not change visible pose")
for c in cases:
    row=by_name[c["name"]]
    if c["name"] in legacy and c["name"]!="zero_blend":
        prior=legacy[c["name"]]["rgb_sha256"]
        assert (digest(images[c["frame"]])!=prior)==(c["name"] in improved),(c,prior,digest(images[c["frame"]]))
    print("native IK convergence product "+json.dumps({"case":c["name"],"frame":c["frame"],
        "endpoint_errors":[n["endpoint_error"] for n in row["native"]],
        "sole_endpoint_errors":[n["sole_endpoint_error"] for n in row["native"]],
        "hip_target_distance":[n["hip_target_distance"] for n in row["native"]],
        "rgb_sha256":digest(images[c["frame"]])}),flush=True)
verify_reopen(project,source,actor,camera,frames,images,legs,feet,records,"solver")
for c,expected in zip(cases,records):
    actual=sample(c)
    assert actual==expected,("exact native solver reopen state",c,actual,expected)
assert project.read_bytes()==source
make_sheet(images,[0,5,10,15,20,25,30,35,40],"solver-baseline-contact-sheet")
report={"method":"actual native human leg solver world joints/real attached model-base sole pivots; not physical mesh contact",
        "canonical_fields":numeric,"source_sha256":digest(source),"cases":cases,"records":records,"native_framing":framing,
        "rgb_sha256":{f:digest(images[f]) for f in frames},
        "note":"full-blend reachable explicit-pole correction verified; no-pole and nonuniform remain legacy; optional same-backend native baseline comparison",
        "legacy_baseline":legacy}
(root/"solver-convergence-product.json").write_text(json.dumps(report,indent=2)+"\n")
print("native two-link IK near-extension converges with exact legacy controls and reopen",flush=True)

no_pole_results=[]
for c in cases:
    if c["name"] not in new_cases:
        continue
    row=by_name[c["name"]]
    n=row["native"][1]
    assert n["pole"] is None and n["info"]["ik_blend"]==1
    p0,p1,p2=n["info"]["ik_solved_joints_world"]
    raw_target=n["target"]
    d=math.dist(p0,raw_target)
    axis=unit(sub(raw_target,p0))
    reference=unit(sub(c["sole_reference"][1],p0))
    rest_radial=radial(reference,axis)
    knee_radial=radial(sub(p1,p0),axis)
    assert math.sqrt(dot(rest_radial,rest_radial))>.01,(c,rest_radial)
    assert math.sqrt(dot(knee_radial,knee_radial))>.1,(c,knee_radial)
    plane_dot=dot(unit(rest_radial),unit(knee_radial))
    assert plane_dot<-.999,(c,plane_dot,p1,raw_target)
    assert all(abs(length-6)<1e-5 for length in n["lengths"])
    assert n["sole_endpoint_error"]<1e-5
    if c["name"].endswith("deeper"):
        assert d<11 and n["endpoint_error"]<.005,(c,n)
    else:
        assert 11.7<d<12,(c,d)
    no_pole_results.append({"name":c["name"],"frame":c["frame"],"target_distance":d,
        "endpoint_error":n["endpoint_error"],"sole_target_error":math.dist(row["soles"][1],raw_target),
        "signed_plane_dot":plane_dot,"joint_lengths":n["lengths"],"joints":[p0,p1,p2],
        "rgb_sha256":digest(images[c["frame"]])})
print("native no-pole off-axis convergence controls "+json.dumps(no_pole_results,sort_keys=True),flush=True)
(root/"no-pole-off-axis.json").write_text(json.dumps(no_pole_results,indent=2)+"\n")
assert all(n["endpoint_error"]<1e-8 and n["sole_target_error"]<1e-8 for n in no_pole_results if not n["name"].endswith("deeper")),"reachable noncollinear no-pole IK did not converge to its target"
print("native noncollinear no-pole IK converges with preserved plane, lengths, soles and render",flush=True)
print("native explicit-pole near-extension precision preserves target, lengths, pole and reopen",flush=True)
