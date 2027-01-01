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

parser=argparse.ArgumentParser(description="native two actor relay")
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
call("project_action",action="new",name="relay checkpoint",folder=str(root/"project"))
call("set_playback",tempo=30,marker=0,playing=False)
call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#8492A2",
     sky_color="#172536",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,brightness=1)
actors=[create("character","courier",{"POS_X":-9,"ROT_Z":90,"RGB_MUL":"#FFE3B5"}),
        create("character","receiver",{"POS_X":9,"ROT_Z":-90,"RGB_MUL":"#85A0C4"})]
rigs=[part_ids(actor) for actor in actors]
heads=[parts["head"] for _,parts in rigs]
eye_origins=[controller(f"head eye-line origin {i}",[0,0,5],head) for i,head in enumerate(heads)]
fronts=[controller(f"head forward {i}",[0,4,5],head) for i,head in enumerate(heads)]
pose(0)
facings=[]
for i,actor in enumerate(actors):
    other=actors[1-i]
    desired=unit(sub(world(other),world(actor)))
    if dot(unit(sub(world(fronts[i]),world(eye_origins[i]))),desired)<0:
        key(actor,0,{"ROT_Z":-90 if i==0 else 90})
        pose(0)
    actual=unit(sub(world(fronts[i]),world(eye_origins[i])))
    assert dot(actual,desired)>.95,(i,world(fronts[i]),world(eye_origins[i]),desired)
    facings.append(actual)
print("native human face proxies point inward "+json.dumps(facings),flush=True)
limbs=[]
free=[]
feet=[]
for i,(_,parts) in enumerate(rigs):
    arms=[parts["left_arm"],parts["right_arm"]]
    arms.sort(key=lambda part:world(part)[1])
    limb=arms[0]
    capabilities=call("configure_ik",save_id=limb)
    assert capabilities["ik_supported"],("native near human arm missing IK support",i,capabilities)
    limbs.append(limb)
    free.append(arms[1])
    for name in ("left_leg","right_leg"):
        feet.append(controller(f"sole pivot {i} {name}",[0,0,-6],parts[name]))
pose(0)
soles=[world(sid) for sid in feet]
ground=soles[0][2]
assert abs(ground)<1e-5 and all(abs(p[2]-ground)<1e-5 for p in soles),("native model base soles",soles)
block("slate platform",(0,0,ground-2),(12,8,.25),"#3E4C5A")
block("checkpoint back wall",(0,36,ground+30),(12,.4,5),"#304255")
for x in (-36,36):
    block("checkpoint pillar",(x,28,ground+24),(.8,.6,3),"#43576A")
    block("pillar capital",(x,28,ground+48),(1,.8,.22),"#5B7283")
for x in (-20,0,20):
    block("floor seam",(x,0,ground+.03),(.035,7,.006),"#63788B")
keylight=create("area_light","soft overhead practical",{"POS_X":-16,"POS_Y":-20,"POS_Z":ground+58,"ROT_X":90,
    "LIGHT_RANGE":140,"LIGHT_STRENGTH":.27,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD5A8",
    "LIGHT_AREA_SIZE_X":32,"LIGHT_AREA_SIZE_Z":32})
call("set_area_light_shape",save_id=keylight,shape="disk")
relay_lights={}
for name,p,col,power in (("warm key",[-26,-24,ground+38],"#FFD4AD",1.4),
                         ("cool fill",[24,-36,ground+28],"#9DBDFF",.42),
                         ("warm rim",[10,18,ground+42],"#F4C38D",1.0)):
    relay_lights[name]=create("point_light",name,xyz(p)|{"LIGHT_RANGE":120,"LIGHT_COLOR":col,"LIGHT_STRENGTH":power,"LIGHT_VOLUME_STRENGTH":0})
pose(0)
origins=[world(sid) for sid in limbs]
transfer=[round(x,4) for x in ((origins[0][0]+origins[1][0])/2,min(p[1] for p in origins)-1.0,min(p[2] for p in origins)-4.0)]
grips=[[-1.8,0,0],[1.8,0,0]]
rest=[[round(x,4) for x in p] for p in (add(origins[0],[2,-1,-8]),add(origins[1],[-2,-1,-8]))]
held=[sub(rest[i],grips[i]) for i in (0,1)]
case=block("sealed relay case",held[0],(.225,.20,.18),"#D9AC64")
latch=block("case dark latch",(0,-8.2,0),(.45,.09,.32),"#31404D",case)
case_path=[(0,held[0]),(6,add(held[0],[(transfer[j]-held[0][j])*.5 for j in range(3)])),
           (12,transfer),(18,transfer),(24,add(transfer,[(held[1][j]-transfer[j])*.5 for j in range(3)])),(30,held[1])]
path(case,case_path)
targets=[]
poles=[]
for i,limb in enumerate(limbs):
    target=controller(f"grip controller {i}",rest[i])
    pole=controller(f"elbow controller {i}",add(origins[i],[0,-8,-4]))
    targets.append(target)
    poles.append(pole)
    result=call("configure_ik",save_id=limb,frame=0,ik_target_save_id=target,ik_pole_save_id=pole,ik_blend=1,ik_angle_offset=0)
    assert result["ik_supported"] and result["ik_modifier_save_id"],result
    rows=[]
    for f,p in case_path:
        if (i==0 and f<=18) or (i==1 and f>=12):
            target_p=add(p,grips[i])
        elif i==0 and f==24:
            target_p=add(rest[i],[(add(transfer,grips[i])[j]-rest[i][j])*.5 for j in range(3)])
        elif i==1 and f==6:
            target_p=add(rest[i],[(add(transfer,grips[i])[j]-rest[i][j])*.5 for j in range(3)])
        else:
            target_p=rest[i]
        if i==1 and f==12:
            target_p=add(target_p,[0,-3,0])
        rows.append((f,target_p))
    path(target,rows)
    accents=(((0,0),(3,-3),(9,-12),(12,-10),(18,-7),(21,-4),(27,0),(30,0)),
             ((0,0),(6,0),(9,4),(12,8),(15,12),(18,9),(24,4),(30,0)))
    for f,angle in accents[i]:
        key(free[i],f,{"ROT_X":angle})

head_review=[]
for i,(original,_) in enumerate(rigs):
    neutral=original["parts"]["head"]["rotation"]
    pose(12)
    candidates=[]
    for pitch in (0,-12,12,-24,24,-36,36):
        for yaw in (0,-12,12):
            angles=[neutral[0]+pitch,neutral[1],neutral[2]+yaw]
            key(heads[i],12,dict(zip(("ROT_X","ROT_Y","ROT_Z"),angles)))
            pose(12)
            alignment=dot(unit(sub(world(fronts[i]),world(eye_origins[i]))),unit(sub(transfer,world(eye_origins[i]))))
            candidates.append((alignment,pitch,yaw,angles))
    baseline=candidates[0][0]
    shallow=[entry for entry in candidates if abs(entry[1])<=24 and entry[0]>baseline+.025 and entry[0]>.55]
    best=max(shallow or candidates,key=lambda row:row[0])
    assert best[0]>baseline+.025 and best[0]>.55,(i,baseline,best)
    weights=(((0,0),(3,.15),(9,.75),(12,1),(15,1),(18,.8),(24,.3),(27,0),(30,0)),
             ((0,0),(6,.1),(9,.45),(12,1),(15,1),(18,1),(24,.65),(27,.2),(30,0)))
    for f,weight in weights[i]:
        angles=[neutral[j]+weight*(best[3][j]-neutral[j]) for j in range(3)]
        key(heads[i],f,dict(zip(("ROT_X","ROT_Y","ROT_Z"),angles)))
    head_review.append({"neutral_alignment":baseline,"transfer_alignment":best[0],"authored_rotation":best[3],
                        "method":"head local forward proxy, not eye tracking"})

wide=create("camera","relay wideshot",{"CAM_FOV":42})
medium=create("camera","relay hands",{"CAM_FOV":42})
for f in (0,15,30):
    aim(wide,f,[0,-68,ground+24],[0,-2,ground+16])
    aim(medium,f,[14,-49,ground+23],[0,-4,ground+19.5])
insert=create("camera","relay grip insert",{"CAM_FOV":32})
for f in (0,15,30):
    aim(insert,f,[4,-31,ground+22],[0,-7,ground+18])
opposite=create("camera","axis negative control",{"CAM_FOV":42})
aim(opposite,0,[0,92,ground+26],[0,0,ground+17])
negative_continuity=call("check_shot_continuity",subject_a_save_id=actors[0],subject_b_save_id=actors[1],camera_a_save_id=wide,camera_b_save_id=opposite)
assert negative_continuity["crossed_180_axis"],negative_continuity
call("delete_timeline",save_id=opposite)
for f,camera in ((0,wide),(15,medium),(30,medium)):
    cut=call("set_camera_cut",camera_save_id=camera,frame=f)
    assert cut["authored_camera_save_id"]==camera and cut["visible_camera_save_ids"]==[camera],cut
call("select_timelines",save_ids=[actors[0]])
pose(12)
continuity=call("check_shot_continuity",subject_a_save_id=actors[0],subject_b_save_id=actors[1],camera_a_save_id=wide,camera_b_save_id=medium)
assert not continuity["crossed_180_axis"] and continuity["camera_angle_change_deg"]<90,continuity
insert_continuity={camera:call("check_shot_continuity",subject_a_save_id=actors[0],subject_b_save_id=actors[1],
                   camera_a_save_id=camera,camera_b_save_id=insert) for camera in (wide,medium)}
assert all(not row["crossed_180_axis"] and row["camera_angle_change_deg"]<90 for row in insert_continuity.values()),insert_continuity
clearance=call("analyze_motion_clearance",save_ids=[actors[0]],obstacle_save_ids=[actors[1]],
               start_frame=0,end_frame=30,step=3,half_extent=4)
assert clearance["clear"] and clearance["collision_count"]==0,clearance


def contact(f):
    pose(f)
    prop=world(case)
    result=[]
    for i,limb in enumerate(limbs):
        actual=call("configure_ik",save_id=limb)
        joints=actual["ik_solved_joints_world"]
        assert actual["ik_target_save_id"]==targets[i] and actual["ik_pole_save_id"]==poles[i] and len(joints)==3,actual
        assert math.dist(joints[2],world(targets[i]))<.25,("unreachable authored IK target",f,i,joints,world(targets[i]))
        result.append({"grip_distance":math.dist(joints[2],add(prop,grips[i])),"joints":joints,"target":world(targets[i])})
    return {"frame":f,"case":prop,"hands":result,"feet":[world(sid) for sid in feet]}


authored_decimal_fields=check_authored_precision()
assert authored_decimal_fields>0
saved=call("project_action",action="save")
assert saved["saved"]
bad=contact(12)
assert bad["hands"][0]["grip_distance"]<.25 and bad["hands"][1]["grip_distance"]>2.5,bad
bad_img,bad_meta=preview(wide,12,"blocking-missed-grip")
key(targets[1],12,xyz(add(transfer,grips[1])))
assert check_authored_precision()>0
call("select_timelines",save_ids=[actors[0]])
pose(12)
assert call("project_action",action="save")["saved"]
fixed=contact(12)
assert all(hand["grip_distance"]<.25 for hand in fixed["hands"]),fixed
fixed_img,fixed_meta=preview(wide,12,"blocking-corrected-grip")
assert changed(bad_img,fixed_img)>32,("contact correction invisible",bad,fixed)
records=[]
for f in range(0,31,3):
    row=contact(f)
    for i,hand in enumerate(row["hands"]):
        if (i==0 and f<=18) or (i==1 and f>=12):
            assert hand["grip_distance"]<.25,(f,i,row)
        if 12<=f<=18:
            assert dot(sub(hand["joints"][2],hand["joints"][0]),facings[i])>1,(f,i,"arm does not reach forward",hand,facings[i])
    assert all(math.dist(p,q)<1e-5 for p,q in zip(row["feet"],soles)),row
    assert math.dist(row["hands"][0]["joints"][2],row["hands"][1]["joints"][2])>2.5,("hands overlap",row)
    records.append(row)
assert records[0]["hands"][1]["grip_distance"]>2 and records[-1]["hands"][0]["grip_distance"]>2
pose(12)
foot_before=state()
foot=call("sample_timeline_motion",save_ids=feet,frames=list(range(0,31,3)),check_foot_slide=True,
          ground_z=ground,contact_tolerance=.02,foot_slide_threshold=.01,speed_spike_threshold=0,jerk_spike_threshold=0)
assert state()==foot_before
assert len(foot["timelines"])==4 and all(not row["foot_slides"] and len(row["samples"])==11 for row in foot["timelines"]),foot
for i,head in enumerate(heads):
    alignment=dot(unit(sub(world(fronts[i]),world(eye_origins[i]))),unit(sub(world(case),world(eye_origins[i]))))
    assert alignment>head_review[i]["neutral_alignment"]+.025,(i,alignment,head_review[i])
    head_review[i]["actual_transfer_alignment"]=alignment
print("native relay contact correction",json.dumps({"before":bad["hands"][1]["grip_distance"],
      "after":fixed["hands"][1]["grip_distance"],"changed_pixels":changed(bad_img,fixed_img),"head_proxy":head_review}),flush=True)

images={}
reviews={}
framing={}
for f in (0,12,18,30):
    camera=wide if f<15 else medium
    pose(f)
    points=eye_origins+[case]+(feet if camera==wide else [])
    report=call("get_camera_framing",camera_save_id=camera,target_save_ids=points,width=width,height=height)
    assert all(row["status"]=="in_frame" and row["safe90"] for row in report["targets"]),(f,report)
    framing[f]=report
for f in (0,5,10,12,15,18,20,25,30):
    camera=wide if f<15 else medium
    pose(f)
    assert call("get_app_state")["active_camera_save_id"]==camera
    images[f],reviews[f]=preview(camera,f,f"shot-{f:02d}")
assert images[0]!=images[12]!=images[30]
insert_images={}
insert_reviews={}
insert_framing={}
for f in (12,18):
    pose(f)
    before=state()
    report=call("get_camera_framing",camera_save_id=insert,target_save_ids=[case]+targets,width=width,height=height)
    assert all(row["status"]=="in_frame" and row["safe90"] for row in report["targets"]),(f,report)
    assert state()==before
    insert_framing[f]=report
    insert_images[f],insert_reviews[f]=preview(insert,f,f"insert-{f:02d}")
    assert insert_images[f]!=images[f],("insert camera did not change framing",f)
visibility={}
for f,camera,targets_to_hide in ((12,wide,actors+[case]),(18,medium,actors+[case])):
    pose(f)
    reference=images[f]
    for sid in targets_to_hide:
        group=[case,latch] if sid==case else list(rigs[actors.index(sid)][1].values())+[sid]
        for child in group:
            call("set_timeline_flags",save_id=child,hide=True)
        pose(f)
        hidden,_=preview(camera,f,f"visibility-{f}-{sid}")
        for child in group:
            call("set_timeline_flags",save_id=child,hide=False)
        pose(f)
        restored,_=preview(camera,f,f"restored-{f}-{sid}")
        assert restored==reference,("visibility probe changed restored render",f,sid)
        count=changed(reference,hidden)
        assert count>(12 if sid==case else 96),("rendered participant not visible",f,sid,count)
        visibility[f"{f}:{sid}"]=count
    assert call("project_action",action="save")["saved"]
insert_visibility={}
for f in (12,18):
    pose(f)
    for sid in (case,latch):
        call("set_timeline_flags",save_id=sid,hide=True)
    pose(f)
    hidden,_=preview(insert,f,f"insert-hidden-case-{f:02d}")
    for sid in (case,latch):
        call("set_timeline_flags",save_id=sid,hide=False)
    pose(f)
    restored,_=preview(insert,f,f"insert-restored-case-{f:02d}")
    assert restored==insert_images[f],("insert restored render changed",f)
    count=changed(insert_images[f],hidden)
    assert count>12,("case is not visible in grip insert",f,count)
    insert_visibility[f]=count
    assert call("project_action",action="save")["saved"]
project=Path(call("get_app_state")["project_file"])
source=project.read_bytes()
exports=[]
for camera,start,end,frames in ((wide,0,15,[0,5,10]),(medium,15,31,[15,20,25,30])):
    out=root/f"sequence-{start:02d}"
    pose(start)
    before=state()
    job=call("export_image_sequence",camera_save_id=camera,output_directory=str(out),start_frame=start,end_frame=end,
             width=width,height=height,fps=6,renderer="realistic",samples=4)
    status=wait(job["job_id"])
    assert status["state"]=="succeeded" and status["camera_save_id"]==camera and status["frames_done"]==len(frames),status
    files=sorted(out.glob("*.png"))
    assert len(files)==len(frames)
    for f,file in zip(frames,files):
        assert decode(file.read_bytes())==images[f],("native export disagrees with shot",f,file)
    after=state()
    assert after[0]["export"]==status
    assert ({k:v for k,v in after[0].items() if k!="export"},*after[1:])==({k:v for k,v in before[0].items() if k!="export"},*before[1:])
    exports.append({"camera":camera,"frames":frames,"status":status})
assert project.read_bytes()==source
selected=[0,12,18,30]


def scene_snapshot(f):
    pose(f)
    app,listed,project_bytes=state()
    ids=sorted(row["save_id"] for row in listed["timelines"])
    rows={}
    for offset in range(0,len(ids),32):
        response=call("get_timelines",save_ids=ids[offset:offset+32],include_keyframes=True,include_children=False)
        rows.update({row["save_id"]:row for row in response["timelines"]})
    assert sorted(rows)==ids
    return {"app":app,"timeline_ids":ids,"timelines":rows,"render":call("get_render_capabilities"),
            "environment":call("get_environment"),"grading":call("get_color_grading"),
            "camera_lenses":{sid:call("get_camera_lens",camera_save_id=sid) for sid in (wide,medium,insert)},
            "camera_effects":{sid:call("list_camera_effects",camera_save_id=sid) for sid in (wide,medium,insert)},
            "resources":call("list_resources"),"assets":call("get_asset_diagnostics"),
            "poses":{sid:call("capture_pose",save_id=sid)["pose"] for sid in actors},
            "ik":{sid:call("configure_ik",save_id=sid) for sid in limbs},
            "source_sha256":digest(project_bytes)}


def differences(old,new,path=""):
    if old==new:
        return []
    if isinstance(old,dict) and isinstance(new,dict):
        return [entry for key in sorted(old.keys()|new.keys())
                for entry in differences(old.get(key,"<missing>"),new.get(key,"<missing>"),f"{path}/{key}")]
    if isinstance(old,list) and isinstance(new,list) and len(old)==len(new):
        return [entry for i,(a,b) in enumerate(zip(old,new)) for entry in differences(a,b,f"{path}/{i}")]
    return [{"path":path,"before":old,"after":new}]


def authored_rows(snapshot):
    def authored(row):
        value={k:v for k,v in row.items() if k not in ("id","selected","world_pos")}
        value["keyframes"]=[{k:v for k,v in key.items() if k not in ("id","selected")} for key in row["keyframes"]]
        return value
    return {sid:authored(row) for sid,row in snapshot["timelines"].items()}


def image_diff(a,b):
    pixels=[(i//3%width,i//3//width,tuple(a[i:i+3]),tuple(b[i:i+3])) for i in range(0,len(a),3) if a[i:i+3]!=b[i:i+3]]
    result={"changed_pixels":len(pixels),"before_sha256":digest(a),"after_sha256":digest(b)}
    if pixels:
        result["bbox"]=[min(p[0] for p in pixels),min(p[1] for p in pixels),
                        max(p[0] for p in pixels)+1,max(p[1] for p in pixels)+1]
        result["max_channel_delta"]=max(abs(a-b) for p in pixels for a,b in zip(p[2],p[3]))
        result["first_changed_pixels"]=pixels[:24]
    return result


pre={}
failures=[]
diagnostics={}
for f in selected:
    camera=wide if f<15 else medium
    snapshot=scene_snapshot(f)
    image,_=preview(camera,f,f"before-reopen-{f:02d}")
    repeat,_=preview(camera,f,f"before-reopen-repeat-{f:02d}")
    pre[f]=(snapshot,image,repeat)
    if image!=images[f] or repeat!=image:
        failures.append(("pre-reopen render mismatch",f))
assert project.read_bytes()==source
assert call("project_action",action="open",path=str(project))["loaded"]
call("select_timelines",save_ids=[actors[0]])
for f in selected:
    camera=wide if f<15 else medium
    after=scene_snapshot(f)
    actual,_=preview(camera,f,f"reopened-{f:02d}")
    repeat,_=preview(camera,f,f"reopened-repeat-{f:02d}")
    before,before_image,before_repeat=pre[f]
    raw_diff=differences(before,after)
    authored_diff=differences(authored_rows(before),authored_rows(after))
    render_diff={key:differences(before[key],after[key],key) for key in ("render","environment","grading","camera_lenses","camera_effects","poses","ik","resources","assets")}
    relevant_app=("project_name","project_folder","project_file","project_changed","project_video_width","project_video_height",
                  "timeline_marker","timeline_length","project_tempo","timeline_playing","timeline_repeat_mode",
                  "project_render_samples","project_render_shadows","project_render_planar_mirrors","project_render_smoke_simulation",
                  "window_state","active_camera_save_id","selected_save_ids")
    app_diff=differences({key:before["app"].get(key) for key in relevant_app},
                         {key:after["app"].get(key) for key in relevant_app},"app")
    pixel_diffs={"original_vs_pre":image_diff(images[f],before_image),
                 "pre_repeat":image_diff(before_image,before_repeat),
                 "pre_vs_reopen":image_diff(before_image,actual),
                 "original_vs_reopen":image_diff(images[f],actual),
                 "reopen_repeat":image_diff(actual,repeat)}
    diagnostics[f]={"pixels":pixel_diffs,"raw_diff":raw_diff,"authored_diff":authored_diff,
                    "render_scene_diff":render_diff,"app_diff":app_diff,"before":before,"after":after}
    if actual!=images[f] or repeat!=actual:
        failures.append(("reopened shot differs",f))
    if authored_diff or app_diff or before["source_sha256"]!=after["source_sha256"]:
        failures.append(("reopened authored scene differs",f))
    if any(pixel_diffs[k]["changed_pixels"] for k in pixel_diffs) or authored_diff or app_diff:
        print("native relay reopen diagnostic "+json.dumps({"frame":f,"pixels":pixel_diffs,
            "authored_diff":authored_diff[:24],"app_diff":app_diff,"raw_diff_count":len(raw_diff),
            "render_scene_diff_counts":{k:len(v) for k,v in render_diff.items()},
            "render_scene_diff_first":{k:v[:8] for k,v in render_diff.items() if v}},sort_keys=True),flush=True)
    try:
        row=contact(f)
        expected=records[f//3]
        assert math.dist(row["case"],expected["case"])<1e-5 and all(math.dist(a,b)<1e-5 for a,b in zip(row["feet"],expected["feet"])),(f,row,expected)
        for hand,prior in zip(row["hands"],expected["hands"]):
            assert abs(hand["grip_distance"]-prior["grip_distance"])<1e-4 and max(math.dist(a,b) for a,b in zip(hand["joints"],prior["joints"]))<1e-4,(f,hand,prior)
    except AssertionError as error:
        failures.append(("reopened contact differs",f,str(error)))
        print(f"native relay reopened contact mismatch frame={f}: {error}",flush=True)
for f in (12,18):
    pose(f)
    image,_=preview(insert,f,f"insert-reopened-{f:02d}")
    repeat,_=preview(insert,f,f"insert-reopened-repeat-{f:02d}")
    if image!=insert_images[f] or repeat!=image:
        failures.append(("reopened insert differs",f))
assert project.read_bytes()==source
if failures:
    (root/"reopen-diagnostics.json").write_text(json.dumps({"failures":failures,"source_sha256":digest(source),
        "authored_project":json.loads(source),"frames":diagnostics},indent=2)+"\n")
    print("native relay strict reopen failures "+json.dumps(failures),flush=True)
assert not failures,failures
sheet_frames=[0,12,15,18,25,30]
sheet=[]
for start in range(0,len(sheet_frames),3):
    for y in range(height):
        sheet.append(b"".join(images[f][y*width*3:(y+1)*width*3] for f in sheet_frames[start:start+3]))
write_png(root/"contact-sheet.png",width*3,height*2,sheet)
write_png(root/"blocking-comparison.png",width*2,height,[bad_img[y*width*3:(y+1)*width*3]+fixed_img[y*width*3:(y+1)*width*3] for y in range(height)])
report={"method":"native IK joint endpoints to explicit centered case side-grip points; forward reach checked against native face direction; base sole pivots at centered platform top, not full mesh collision proof",
        "face_direction":"+Y human face proxy verified in original rendered side view; eye-line origin at head local Z5, not eye tracking",
        "native_cube_pivot":"explicit centered pivot; radius8 mesh from native temp_update_shape",
        "facing_vectors":facings,"framing_pivots":framing,
        "authored_precision":{"decimal_places":5,"checked_numeric_fields":authored_decimal_fields,
                              "contract":"native JSON writer formats nonintegers with %.5f; authored keys canonical before rendering"},
        "actors":actors,"limbs":limbs,"targets":targets,"poles":poles,"case":case,"ground":ground,
        "head_forward_proxy":head_review,"correction":{"before":bad,"after":fixed,"changed_pixels":changed(bad_img,fixed_img)},
        "contacts":records,"foot_motion":foot,"root_clearance_proxy":clearance,"shot_continuity":continuity,"negative_axis_control":negative_continuity,
        "rendered_visibility_controls":visibility,"shot_reviews":reviews,"contact_sheet_frames":sheet_frames,"exports":exports,
        "insert_continuity":insert_continuity,"insert_framing":insert_framing,"insert_reviews":insert_reviews,
        "insert_case_visibility":insert_visibility,
        "aesthetic_review":"contact sheet requires visual inspection; no automatic aesthetic pass claim"}
(root/"relay-review.json").write_text(json.dumps(report,indent=2)+"\n")
print("native two human relay corrects a missed grip, preserves planted feet, exact shot exports and reopen",flush=True)

import subprocess
import sys

fill=relay_lights["cool fill"]
meter_cli=Path(__file__).resolve().parents[1]/"tools"/"review_shot.py"
lighting_frames=[("shot",f,wide if f<15 else medium) for f in sheet_frames]+[("insert",f,insert) for f in (12,18)]
old_source=project.read_bytes()
assert old_source==source
destination=root/"lighting-revision"
saved=call("project_action",action="save_as",name="lighting-revision",folder=str(destination))
assert saved["saved"],saved
copy=Path(call("get_app_state")["project_file"])
assert copy.parent.resolve()==destination.resolve() and copy!=project and project.read_bytes()==old_source
stable_target=poles[0]

def select_focus():
    call("select_timelines",save_ids=[stable_target])
    assert call("get_app_state")["selected_save_ids"]==[stable_target]

select_focus()
pose(0)
assert call("project_action",action="save")["saved"]
base_copy=copy.read_bytes()

def capture_state(f):
    snapshot=scene_snapshot(f)
    rows=authored_rows(snapshot)
    positions={sid:row["world_pos"] for sid,row in snapshot["timelines"].items()}
    geometry=contact(f)
    cam=wide if f<15 else medium
    framing_now=call("get_camera_framing",camera_save_id=cam,target_save_ids=eye_origins+[case]+feet,
                     width=width,height=height)
    continuity_now=call("check_shot_continuity",subject_a_save_id=actors[0],subject_b_save_id=actors[1],
                        camera_a_save_id=wide,camera_b_save_id=medium)
    app_keys=("timeline_length","timeline_marker","project_tempo","timeline_playing","active_camera_save_id",
              "selected_save_ids","project_video_width","project_video_height","project_render_samples",
              "project_render_shadows","project_render_planar_mirrors","project_render_smoke_simulation")
    return {"rows":rows,"positions":positions,"contact":geometry,"framing":framing_now,"continuity":continuity_now,
            "app":{key:snapshot["app"].get(key) for key in app_keys},
            **{key:snapshot[key] for key in ("render","environment","grading","camera_lenses","camera_effects","resources","assets","poses","ik")}}

def pixel(img,x,y):
    i=(y*width+x)*3
    return img[i:i+3]

def region_near(img,hidden,uv,name):
    x,y=int(uv[0]*width),int(uv[1]*height)
    offsets=sorted(((dx,dy) for dx in range(-6,7) for dy in range(-6,7)),
                   key=lambda p:(p[0]*p[0]+p[1]*p[1],p[1],p[0]))
    for dx,dy in offsets:
        xx,yy=x+dx,y+dy
        if 1<=xx<width-1 and 1<=yy<height-1:
            rect=[xx-1,yy-1,xx+2,yy+2]
            visible=sum(pixel(img,i,j)!=pixel(hidden,i,j)
                        for j in range(rect[1],rect[3]) for i in range(rect[0],rect[2]))
            if visible==9:
                return {"name":name,"rect":rect,"seed_uv":uv,"baseline_hide_changed_pixels":visible}
    return None

def meter(camera,f,name,regions,reference):
    out=root/name
    args=[sys.executable,str(meter_cli),"--port",str(opts.disposable_editor),"--camera",camera,
          "--frame",str(f),"--frame",str(f+1),"--width",str(width),"--height",str(height),"--renderer","realistic",
          "--samples","4","--output",str(out)]
    for region in regions:
        args.extend(["--meter-region",region["name"],*map(str,region["rect"])])
    before=state()
    adjacent,_=preview(camera,f+1,name+"-adjacent-direct")
    assert state()==before
    result=subprocess.run(args,capture_output=True,text=True,timeout=180)
    assert result.returncode==0,(result.stdout,result.stderr)
    assert state()==before
    manifest=json.loads((out/"manifest.json").read_text())
    assert manifest["requested_frames"]==[f,f+1] and len(manifest["frames"])==2
    for expected_frame,expected_image,frame in zip((f,f+1),(reference,adjacent),manifest["frames"]):
        assert frame["native"]["frame"]==expected_frame and frame["native"]["camera_save_id"]==camera
        assert decode((out/frame["file"]).read_bytes())==expected_image
        actual=frame["meter_regions"]
        assert len(actual)==len(regions)
        assert actual[0]["tone_histogram"]==frame["native"]["tone_histogram"]
        assert [r["name"] for r in actual]==[r["name"] for r in regions]
    return {r["name"]:r for r in manifest["frames"][0]["meter_regions"]}

base={}
candidate={}
states={}
regions_by_shot={}
for kind,f,cam in lighting_frames:
    label=f"{kind}-{f:02d}"
    pose(f)
    before=state()
    direct,_=preview(cam,f,"lighting-before-"+label)
    expected=images[f] if kind=="shot" else insert_images[f]
    assert direct==expected,("owned baseline differs",label)
    assert state()==before and project.read_bytes()==old_source and copy.read_bytes()==base_copy
    base[label]={"pixels":direct}
    if f not in states:
        states[f]=capture_state(f)
    if kind=="shot" and f in (12,18):
        pose(f)
        native=call("get_camera_framing",camera_save_id=cam,target_save_ids=eye_origins+[case],width=width,height=height)
        chosen=[{"name":"full","rect":[0,0,width,height]}]
        for i,sid in enumerate(actors+[case]):
            hidden=decode((root/f"visibility-{f}-{sid}.png").read_bytes())
            region=region_near(direct,hidden,native["targets"][i]["uv"],
                               ("courier-face-proxy","receiver-face-proxy","case-proxy")[i])
            if region is None:
                assert i==2,("no baseline face proxy ROI with native hide contribution",label,i)
            else:
                chosen.append(region)
        chosen.append({"name":"far-frame-reference","rect":[8,8,16,16]})
        regions_by_shot[label]=chosen
    elif kind=="insert":
        native=call("get_camera_framing",camera_save_id=cam,target_save_ids=[case],width=width,height=height)
        hidden=decode((root/f"insert-hidden-case-{f:02d}.png").read_bytes())
        region=region_near(direct,hidden,native["targets"][0]["uv"],"case-proxy")
        assert region is not None,("no visible insert case-proxy ROI",label)
        regions_by_shot[label]=[{"name":"full","rect":[0,0,width,height]},region]
    if label in regions_by_shot:
        base[label]["meter"]=meter(cam,f,"lighting-meter-before-"+label,regions_by_shot[label],direct)
assert project.read_bytes()==old_source and copy.read_bytes()==base_copy

pose(0)
row=call("get_timeline",save_id=fill)
print("native relay lighting baseline fill "+json.dumps(row,sort_keys=True),flush=True)
assert row["values"]["LIGHT_RANGE"]==120 and row["values"]["LIGHT_STRENGTH"]==.42,row
if row["animated"]:
    assert len(row["keyframes"])==1 and row["keyframes"][0]["frame"]==0,row
    assert row["keyframes"][0]["values"]==row["values"],row
baseline_fill=states[0]["rows"][fill]
for before in states.values():
    assert before["rows"][fill]==baseline_fill,("fill is not constant",before["rows"][fill],baseline_fill)
practical_pos=[4,-8,ground+32]
edits=canonical(xyz(practical_pos)|{"LIGHT_RANGE":16,"LIGHT_STRENGTH":.25,"LIGHT_COLOR":"#C7D8F2","LIGHT_VOLUME_STRENGTH":0})
practical=create("point_light","receiver practical",edits)
assert practical not in states[0]["rows"]
select_focus()
pose(0)
assert check_authored_precision()>0
assert call("project_action",action="save")["saved"]
candidate_source=copy.read_bytes()
assert candidate_source!=base_copy and project.read_bytes()==old_source
candidate_states={}
expected_values=dict(edits)
expected_values["LIGHT_COLOR"]=int("F2D8C7",16)
practical_row=None

def compare_lighting_state(before,after):
    global practical_row
    assert after["rows"].keys()==before["rows"].keys()|{practical}
    assert {sid:row for sid,row in after["rows"].items() if sid!=practical}==before["rows"]
    assert after["positions"].keys()==before["positions"].keys()|{practical}
    assert {sid:value for sid,value in after["positions"].items() if sid!=practical}==before["positions"]
    assert {k:v for k,v in before.items() if k not in ("rows","positions")}=={k:v for k,v in after.items() if k not in ("rows","positions")}
    assert after["positions"][practical]==practical_pos
    row=after["rows"][practical]
    assert row["save_id"]==practical and row["name"]=="receiver practical" and row["type"]=="Point light",row
    assert row["values"]==expected_values,differences(expected_values,row["values"])
    assert not row["hide"] and not row["ghost"] and not row["lock"] and row["casts_shadows"] and row["falloff_mode"]=="legacy",row
    assert row["renderer_visibility"]=={"quick":True,"standard":True,"realistic":True},row
    assert row["animated"] and row["keyframe_count"]==len(row["keyframes"])==1,row
    assert row["keyframes"][0]["frame"]==0 and row["keyframes"][0]["values"]==expected_values,row
    if practical_row is None:
        practical_row=row
        print("native relay localized practical "+json.dumps(row,sort_keys=True),flush=True)
    else:
        assert row==practical_row,(differences(practical_row,row))

for kind,f,cam in lighting_frames:
    label=f"{kind}-{f:02d}"
    pose(f)
    direct,_=preview(cam,f,"lighting-after-"+label)
    repeat,_=preview(cam,f,"lighting-after-repeat-"+label)
    assert direct==repeat,(label,"lighting repeat differs")
    if label in ("shot-12","shot-18"):
        assert changed(base[label]["pixels"],direct)>0,(label,"practical had no visible response")
    if f not in candidate_states:
        actual=capture_state(f)
        compare_lighting_state(states[f],actual)
        candidate_states[f]=actual
    candidate[label]={"pixels":direct}
    if label in regions_by_shot:
        candidate[label]["meter"]=meter(cam,f,"lighting-meter-after-"+label,regions_by_shot[label],direct)
    assert copy.read_bytes()==candidate_source and project.read_bytes()==old_source

assert call("project_action",action="open",path=str(copy))["loaded"]
select_focus()
for kind,f,cam in lighting_frames:
    label=f"{kind}-{f:02d}"
    pose(f)
    actual,_=preview(cam,f,"lighting-after-reopened-"+label)
    assert actual==candidate[label]["pixels"]
    assert capture_state(f)==candidate_states[f]
    assert copy.read_bytes()==candidate_source and project.read_bytes()==old_source

comparisons={}
for label,regions in regions_by_shot.items():
    comparisons[label]={}
    for region in regions:
        name=region["name"]
        before=base[label]["meter"][name]
        after=candidate[label]["meter"][name]
        comparisons[label][name]={"region":region,"before":{"mean":before["mean_luma_rec709_code"],
            "percentile":before["luma_percentile_code"],"clipped":before["tone_histogram"]["any_channel_255_pixels"]},
            "after":{"mean":after["mean_luma_rec709_code"],"percentile":after["luma_percentile_code"],
            "clipped":after["tone_histogram"]["any_channel_255_pixels"]}}
new_clipped={}
for label,entry in candidate.items():
    before=base[label]["pixels"]
    after=entry["pixels"]
    new_clipped[label]=sum(255 in after[i:i+3] and 255 not in before[i:i+3] for i in range(0,len(before),3))
screen_checks={}
for label in ("shot-12","shot-18"):
    meter_rows=comparisons[label]
    receiver=meter_rows["receiver-face-proxy"]
    courier=meter_rows["courier-face-proxy"]
    far=meter_rows["far-frame-reference"]
    screen_checks[label]={"receiver_plus_six":receiver["after"]["mean"]-receiver["before"]["mean"]>=6,
        "receiver_no_new_clipping":receiver["after"]["clipped"]<=receiver["before"]["clipped"],
        "courier_within_three":abs(courier["after"]["mean"]-courier["before"]["mean"])<=3,
        "full_no_new_clipping":meter_rows["full"]["after"]["clipped"]<=meter_rows["full"]["before"]["clipped"],
        "courier_no_new_clipping":courier["after"]["clipped"]<=courier["before"]["clipped"],
        "far_patch_within_three":abs(far["after"]["mean"]-far["before"]["mean"])<=3}
    assert "case-proxy" in meter_rows,label
    prop=meter_rows["case-proxy"]
    screen_checks[label]["case_relative_contrast_not_degraded"]=(prop["after"]["mean"]-far["after"]["mean"])>=(prop["before"]["mean"]-far["before"]["mean"])-3
    screen_checks[label]["case_within_three"]=abs(prop["after"]["mean"]-prop["before"]["mean"])<=3
    screen_checks[label]["case_no_new_clipping"]=prop["after"]["clipped"]<=prop["before"]["clipped"]
for label in ("insert-12","insert-18"):
    prop=comparisons[label]["case-proxy"]
    full=comparisons[label]["full"]
    screen_checks[label]={"case_within_three":abs(prop["after"]["mean"]-prop["before"]["mean"])<=3,
                           "case_no_new_clipping":prop["after"]["clipped"]<=prop["before"]["clipped"],
                           "full_no_new_clipping":full["after"]["clipped"]<=full["before"]["clipped"]}
rows=[]
for kind,f,_ in lighting_frames:
    label=f"{kind}-{f:02d}"
    for y in range(height):
        rows.append(base[label]["pixels"][y*width*3:(y+1)*width*3]+candidate[label]["pixels"][y*width*3:(y+1)*width*3])
write_png(root/"lighting-before-after-sheet.png",width*2,height*len(lighting_frames),rows)
result={"method":"fixed display-space regions near native projections, nine baseline pixels changed under native subject hide; not segmentation, film exposure or physical photometry",
        "screen_side":"receiver is screen-left in original wide and medium; original stage contact geometry held fixed",
        "revision":{"operation":"add localized point light; preserve all original lights","save_id":practical,"values":edits},
        "original_source":digest(old_source),"candidate_source":digest(candidate_source),
        "comparisons":comparisons,"screening_checks":screen_checks,"new_clipped_pixels":new_clipped,
        "changed_pixels":{label:changed(base[label]["pixels"],entry["pixels"]) for label,entry in candidate.items()},
        "visual_review":"candidate only; inspect actual before/after images before any improvement claim"}
(root/"lighting-review.json").write_text(json.dumps(result,indent=2)+"\n")
print("native relay lighting diagnostic "+json.dumps(result),flush=True)
print("native relay lighting revision exact authored state, fixed ROI and reopen verified",flush=True)
assert all(all(checks.values()) for checks in screen_checks.values()) and not any(new_clipped.values()),(screen_checks,new_clipped)
print("native relay lighting localized practical passed quantitative screening; visual review still required",flush=True)
