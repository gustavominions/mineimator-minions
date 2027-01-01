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

parser=argparse.ArgumentParser(description="native walking reference and leg calibration")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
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


actor,parts,legs,feet,eye,camera,neutral=scene("walk-reference")
presets=call("list_motion_presets")["presets"]
walk=next(row for row in presets if row["id"]=="walk")
assert walk["length_frames"]==20 and walk["tempo"]==24 and walk["default_stride_per_cycle"]==16,walk
applied=call("apply_motion_preset",save_id=actor,preset_id="walk",start_frame=0,cycles=1,
             speed_scale=1,amplitude_scale=1,apply_root_stride=True)
assert applied["end_frame"]==20 and applied["keyframes_authored"]==walk["keyframe_count"],applied
pose(0)
path,numeric=save()
source=path.read_bytes()
records=[frame_record(f,actor,legs,feet) for f in range(21)]
assert abs(records[0]["root"][1])<1e-5 and abs(records[-1]["root"][1]-16)<1e-5,records
assert all(records[f+1]["root"][1]>=records[f]["root"][1] for f in range(20)),records
assert max(row["soles"][0][2] for row in records)>1 and max(row["soles"][1][2] for row in records)>1,records
windows=contact_windows(records)
pose(0)
before=state()
motion=call("sample_timeline_motion",save_ids=feet,frames=list(range(21)),check_foot_slide=True,
            ground_z=0,contact_tolerance=.1,foot_slide_threshold=.1,speed_spike_threshold=0,jerk_spike_threshold=0)
assert state()==before
assert motion["fps"]==24 and motion["frame_count"]==21 and len(motion["timelines"])==2,motion
for i,report in enumerate(motion["timelines"]):
    assert report["save_id"]==feet[i] and len(report["samples"])==21,report
    for f,sample in enumerate(report["samples"]):
        assert sample["frame"]==f and math.dist(sample["world_pos"],records[f]["soles"][i])<1e-5,(f,sample,records[f])
frames=[0,4,8,12,16,20]
images,framing=take_frames(camera,frames,"walk",eye,feet)
assert len({digest(v) for v in images.values()})==len(frames)
verify_reopen(path,source,actor,camera,frames,images,legs,feet,records,"walk")
make_sheet(images,frames,"walk-contact-sheet")
baseline={"walk":walk,"applied":applied,"neutral_soles":neutral,"canonical_fields":numeric,"records":records,
          "support_intent_windows":windows,"native_motion":motion,"native_framing":framing,
          "source_sha256":digest(source),"rgb_sha256":{f:digest(images[f]) for f in frames}}
(root/"walk-reference.json").write_text(json.dumps(baseline,indent=2)+"\n")
print("native walk preset actual world sole samples "+json.dumps(windows),flush=True)

actor,parts,legs,feet,eye,camera,neutral=scene("walk-ik-calibration")
capabilities=[call("configure_ik",save_id=sid) for sid in legs]
calibration={"capabilities":capabilities,"neutral_soles":neutral,
             "method":"actual attached native model-base sole pivot versus actual native IK solved endpoint; not physical mesh contact"}
if all(cap["ik_supported"] for cap in capabilities):
    for f,y in ((0,0),(5,2),(10,4)):
        key(actor,f,{"POS_Y":y,"POS_Z":-2})
    targets=[]
    poles=[]
    for i,leg in enumerate(legs):
        p=neutral[i]
        target=controller("world foot target "+str(i),p)
        pole=controller("forward knee pole "+str(i),[p[0]+.1,6,6])
        targets.append(target)
        poles.append(pole)
        for f,y in ((0,0),(5,2),(10,4)):
            key(pole,f,xyz([p[0]+.1,y+6,6]))
        for f,dy,z in ((0,0,0),(5,3,2),(10,6,0)):
            key(target,f,xyz([p[0],p[1]+(dy if i==0 else 0),z if i==0 else 0]))
        pose(0)
        result=call("configure_ik",save_id=leg,frame=0,ik_target_save_id=target,ik_pole_save_id=pole,
                    ik_blend=1,ik_angle_offset=0)
        assert result["ik_supported"] and result["ik_modifier_save_id"],result

    def calibrated(f):
        row=frame_record(f,actor,legs,feet)
        row["legs"]=[]
        for i,leg in enumerate(legs):
            info=call("configure_ik",save_id=leg)
            joints=info["ik_solved_joints_world"]
            assert info["ik_target_save_id"]==targets[i] and info["ik_pole_save_id"]==poles[i] and len(joints)==3,info
            target=world(targets[i])
            assert math.dist(joints[2],target)<.25,(f,i,joints,target)
            row["legs"].append({"target":target,"joints":joints,
                                "endpoint_target_distance":math.dist(joints[2],target),
                                "attached_sole_endpoint_distance":math.dist(row["soles"][i],joints[2])})
        return row

    pose(0)
    path2,numeric2=save()
    source2=path2.read_bytes()
    samples=[calibrated(f) for f in range(11)]
    frames2=[0,5,10]
    images2,framing2=take_frames(camera,frames2,"ik",eye,feet)
    assert images2[0]!=images2[5]!=images2[10]
    verify_reopen(path2,source2,actor,camera,frames2,images2,legs,feet,samples,"ik")
    for f in range(11):
        reopened=calibrated(f)
        original=samples[f]
        for actual,expected in zip(reopened["legs"],original["legs"]):
            assert math.dist(actual["target"],expected["target"])<1e-5
            assert all(math.dist(a,b)<1e-5 for a,b in zip(actual["joints"],expected["joints"])),(f,actual,expected)
        assert all(math.dist(a,b)<1e-5 for a,b in zip(reopened["soles"],original["soles"])),(f,reopened,original)
    assert path2.read_bytes()==source2
    make_sheet(images2,frames2,"ik-calibration-sheet")
    residuals=[max(row["legs"][i]["attached_sole_endpoint_distance"] for row in samples) for i in range(2)]
    calibration.update({"native_leg_ik_available":True,"targets":targets,"poles":poles,"samples":samples,
                        "max_attached_sole_endpoint_residual":residuals,"canonical_fields":numeric2,
                        "native_framing":framing2,"source_sha256":digest(source2),
                        "rgb_sha256":{f:digest(images2[f]) for f in frames2}})
    print("native walking leg IK attached sole endpoint residual "+json.dumps(residuals),flush=True)
else:
    calibration["native_leg_ik_available"]=False
    print("native walking leg IK unavailable "+json.dumps(capabilities),flush=True)
assert path.read_bytes()==source
(root/"walk-ik-calibration.json").write_text(json.dumps(calibration,indent=2)+"\n")
print("native walking preset actual integer sole motion and independent leg IK calibration verified",flush=True)

actor,parts,legs,feet,eye,camera,neutral=scene("walk-grounded-approach")
assert all(call("configure_ik",save_id=sid)["ik_supported"] for sid in legs)
root_path=[
    (0,(0,0,-.25)),(2,(-.15,.3,-.4)),(5,(-.5,1.6,-.8)),(10,(0,4,-.95)),
    (15,(.5,8,-.85)),(20,(0,12,-.95)),(25,(-.4,14.6,-.75)),(30,(0,16,-.25)),(36,(0,16,-.25))
]
for f,p in root_path:
    key(actor,f,xyz(p))
for f,left,pitch,roll in ((0,0,0,0),(5,-12,3,-2),(10,-4,4,0),(15,12,4,2),
                          (20,6,3,0),(25,-8,2,-2),(30,0,0,0),(36,0,0,0)):
    key(parts["left_arm"],f,{"ROT_X":left})
    key(parts["right_arm"],f,{"ROT_X":-left})
    key(parts["body"],f,{"ROT_X":pitch,"ROT_Z":roll})

foot_paths=[
    [(0,0,0),(2,0,0),(5,3.5,2),(8,6.5,1),(10,8,0),(20,8,0),
     (22,9.5,.8),(25,12,2),(28,15,1),(30,16,0),(36,16,0)],
    [(0,0,0),(10,0,0),(12,3,1),(15,8,2),(18,13,1),(20,16,0),(36,16,0)]
]
targets3=[]
poles3=[]
for i,leg in enumerate(legs):
    p=neutral[i]
    target=controller("grounded step target "+str(i),p)
    pole=controller("forward knee pole "+str(i),[p[0]+.1,6,6])
    targets3.append(target)
    poles3.append(pole)
    for f,dy,z in foot_paths[i]:
        key(target,f,xyz([p[0],p[1]+dy,z]))
    for f,pos in root_path:
        key(pole,f,xyz([p[0]+pos[0]+.1,pos[1]+6,6]))
    key(leg,0,{"ROT_X":45})
    pose(0)
    result=call("configure_ik",save_id=leg,frame=0,ik_target_save_id=target,
                ik_pole_save_id=pole,ik_blend=1,ik_angle_offset=0)
    assert result["ik_supported"] and result["ik_modifier_save_id"],result

threequarter=create("camera","approach three quarter",{"CAM_FOV":42})
for f in (0,20,36):
    aim(threequarter,f,[-52,-32,29],[0,8,16])
axis_start=controller("walk axis start",[0,0,0])
axis_end=controller("walk axis destination",[0,16,0])
pose(15)
continuity=call("check_shot_continuity",subject_a_save_id=axis_start,subject_b_save_id=axis_end,
                camera_a_save_id=camera,camera_b_save_id=threequarter)
assert not continuity["crossed_180_axis"] and continuity["camera_angle_change_deg"]<90,continuity
call("select_timelines",save_ids=[actor])
pose(0)
path3,numeric3=save()
source3=path3.read_bytes()


def approach_record(f):
    row=frame_record(f,actor,legs,feet)
    row["legs"]=[]
    for i,leg in enumerate(legs):
        info=call("configure_ik",save_id=leg)
        joints=info["ik_solved_joints_world"]
        assert info["ik_target_save_id"]==targets3[i] and info["ik_pole_save_id"]==poles3[i] and len(joints)==3,info
        target=world(targets3[i])
        distance=math.dist(joints[2],target)
        residual=math.dist(row["soles"][i],joints[2])
        assert distance<.005 and residual<1e-5,("native leg endpoint or attached sole mismatch",f,i,distance,residual,joints,target,row)
        assert math.dist(joints[0],target)<12,("unreachable leg geometry",f,i,joints,target)
        row["legs"].append({"target":target,"joints":joints,"endpoint_target_distance":distance,
                            "attached_sole_endpoint_distance":residual})
    row["arm_pitch"]=[call("get_timeline",save_id=parts[name])["values"].get("ROT_X",0) for name in ("left_arm","right_arm")]
    body=call("get_timeline",save_id=parts["body"])["values"]
    row["body_pitch_roll"]=[body.get("ROT_X",0),body.get("ROT_Z",0)]
    return row


approach=[approach_record(f) for f in range(37)]
support=[]
for foot,start,end,forward in ((1,0,10,0),(0,10,20,8),(1,20,36,16),(0,30,36,16)):
    points=[approach[f]["soles"][foot] for f in range(start,end+1)]
    target=[neutral[foot][0],neutral[foot][1]+forward,0]
    max_abs_z=max(abs(p[2]) for p in points)
    max_drift=max(math.dist(p[:2],points[0][:2]) for p in points)
    max_target_distance=max(math.dist(p,target) for p in points)
    assert max_abs_z<.005 and max_drift<.005 and max_target_distance<.005,(foot,start,end,points,target)
    support.append({"foot":foot,"start":start,"end":end,"target":target,"max_abs_z":max_abs_z,
                    "max_xy_drift_from_first":max_drift,"max_target_distance":max_target_distance})
for row in approach:
    assert any(abs(p[2])<.005 for p in row["soles"]),("no sampled nominal support",row)
    assert all(p[2]>-.005 for p in row["soles"]),("sampled sole below nominal floor",row)
for i,f,z in ((0,5,2),(1,15,2),(0,25,2)):
    assert abs(approach[f]["soles"][i][2]-z)<.005,(i,f,approach[f])
assert all(approach[f+1]["root"][1]>=approach[f]["root"][1] for f in range(36)),approach
assert approach[0]["root"]==[0,0,-.25] and approach[30]["root"]==[0,16,-.25],approach
assert all(row["root"]==approach[30]["root"] and row["arm_pitch"]==approach[30]["arm_pitch"] and
           row["body_pitch_roll"]==approach[30]["body_pitch_roll"] for row in approach[30:]),approach[30:]
assert approach[5]["root"][0]<0<approach[15]["root"][0] and approach[25]["root"][0]<0
assert approach[5]["arm_pitch"]==[-12,12] and approach[15]["arm_pitch"]==[12,-12],approach
assert approach[5]["body_pitch_roll"]==[3,-2] and approach[15]["body_pitch_roll"]==[4,2],approach
pose(0)
before=state()
motion3=call("sample_timeline_motion",save_ids=feet,frames=list(range(37)),check_foot_slide=True,
             ground_z=0,contact_tolerance=.01,foot_slide_threshold=.01,speed_spike_threshold=0,jerk_spike_threshold=0)
assert state()==before
assert motion3["frame_count"]==37 and motion3["fps"]==24,motion3
for i,report in enumerate(motion3["timelines"]):
    assert report["save_id"]==feet[i] and len(report["samples"])==37 and not report["foot_slides"],report
    for f,sample in enumerate(report["samples"]):
        assert sample["frame"]==f and math.dist(sample["world_pos"],approach[f]["soles"][i])<1e-5,(f,sample,approach[f])

sheet_frames3=[0,5,10,15,20,25,30,33,36]
comparison_frames=[0,8,13,17,22,30]
export_frames=list(range(0,37,4))
frames3=sorted(set(sheet_frames3+comparison_frames+export_frames))
images3,framing3=take_frames(camera,frames3,"approach",eye,feet)
assert len({digest(images3[f]) for f in (0,5,10,15,20,25,30)})==7
assert images3[30]==images3[33]==images3[36],("stop pose still changed")
quarter_frames=[5,15,25]
quarter_images,quarter_framing=take_frames(threequarter,quarter_frames,"approach-quarter",eye,feet)
assert all(quarter_images[f]!=images3[f] for f in quarter_frames)
make_sheet(images3,sheet_frames3,"approach-contact-sheet")
make_sheet(quarter_images,quarter_frames,"approach-quarter-sheet")

comparison_rows=[]
for seq,selected in ((images,frames),(images3,comparison_frames)):
    for start in range(0,len(selected),3):
        for y in range(height):
            comparison_rows.append(b"".join(seq[f][y*width*3:(y+1)*width*3] for f in selected[start:start+3]))
write_png(root/"walk-reference-approach-comparison.png",width*3,height*4,comparison_rows)

pose(0)
before=state()
sequence=root/"approach-sequence"
job=call("export_image_sequence",camera_save_id=camera,output_directory=str(sequence),start_frame=0,end_frame=37,
         width=width,height=height,fps=6,renderer="realistic",samples=4)
status=wait(job["job_id"])
assert status["state"]=="succeeded" and status["camera_save_id"]==camera and status["frames_done"]==len(export_frames),status
files=sorted(sequence.glob("*.png"),key=lambda p:int(p.stem.rsplit("_",1)[-1]))
assert len(files)==len(export_frames),files
for f,file in zip(export_frames,files):
    assert decode(file.read_bytes())==images3[f],("native approach export differs",f,file)
after=state()
assert after[0]["export"]==status
assert ({k:v for k,v in after[0].items() if k!="export"},*after[1:])==({k:v for k,v in before[0].items() if k!="export"},*before[1:])
assert path3.read_bytes()==source3

verify_reopen(path3,source3,actor,camera,sheet_frames3,images3,legs,feet,approach,"approach")
for f in range(37):
    reopened=approach_record(f)
    expected=approach[f]
    assert reopened["arm_pitch"]==expected["arm_pitch"] and reopened["body_pitch_roll"]==expected["body_pitch_roll"],(f,reopened,expected)
    assert math.dist(reopened["root"],expected["root"])<1e-5,(f,reopened,expected)
    assert all(math.dist(a,b)<1e-5 for channel in ("hips","soles") for a,b in zip(reopened[channel],expected[channel])),(f,reopened,expected)
    for actual,prior in zip(reopened["legs"],expected["legs"]):
        assert math.dist(actual["target"],prior["target"])<1e-5 and all(math.dist(a,b)<1e-5 for a,b in zip(actual["joints"],prior["joints"])),(f,actual,prior)
for f in quarter_frames:
    pose(f)
    actual,_=preview(threequarter,f,f"approach-quarter-reopened-{f:02d}")
    repeat,_=preview(threequarter,f,f"approach-quarter-reopened-repeat-{f:02d}")
    assert actual==quarter_images[f] and repeat==actual,("reopened second camera differs",f)
assert path3.read_bytes()==source3 and path.read_bytes()==source and path2.read_bytes()==source2
report={"method":"explicit world IK targets, real native attached base sole and solved endpoint agreement at sampled integer frames; not continuous, collision or mesh contact proof",
        "reference_source_sha256":digest(source),"reference_support_windows":windows,
        "duration":{"reference_frames":20,"approach_frames":36,"tempo":24,"note":"different authored pace; same forward distance16; compare visually at approximate path positions"},
        "reference_comparison_frames":frames,"approach_comparison_frames":comparison_frames,
        "canonical_fields":numeric3,"pre_ik_leg_seed_pitch":45,"source_sha256":digest(source3),"samples":approach,"support_windows":support,
        "native_motion":motion3,"framing":framing3,"quarter_framing":quarter_framing,"camera_continuity":continuity,
        "export_status":status,"export_frames":export_frames,
        "rgb_sha256":{f:digest(images3[f]) for f in frames3},
        "visual_review":"actual renders require human or agent critique; no numeric aesthetic score"}
(root/"walk-grounded-approach.json").write_text(json.dumps(report,indent=2)+"\n")
print("native grounded approach actual sole support "+json.dumps(support),flush=True)
print("native grounded approach and stop exact native motion, rendered export and reopen verified",flush=True)
