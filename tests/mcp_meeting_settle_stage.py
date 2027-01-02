import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import time
import urllib.request
import zlib

parser=argparse.ArgumentParser(description="native read-only walk approach planner")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
parser.add_argument("--planner",required=True,type=Path)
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


def scene(name,origin,distance):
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
    def at(p):
        return [a+b for a,b in zip(origin,p)]
    floor=block("slate walkway",at((0,8,-2)),(6,8,.25),"#3E4C5A")
    floor_top=[controller("walkway top corner "+str(i),[x,y,8],floor)
               for i,(x,y) in enumerate(((-8,-8),(8,-8),(-8,8),(8,8)))]
    floor_bottom=controller("walkway underside",[0,0,-8],floor)
    for x in (-12,12):
        block("walkway seam",at((x,8,.03)),(.035,6,.006),"#63788B")
    destination=block("destination marker",at((0,distance+8,.25)),(.55,.025,.03),"#D9AC64")
    destination_base=controller("destination lower face",[0,0,-8],destination)
    block("back wall",at((30,8,24)),(.4,9,4),"#304255")
    for y in (-22,36):
        block("checkpoint pillar",at((23,y,18)),(.7,.7,2.25),"#43576A")
    lamp=create("area_light","soft overhead practical",xyz(at((-16,-8,58)))|{"ROT_X":90,
        "LIGHT_RANGE":140,"LIGHT_STRENGTH":.27,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD5A8",
        "LIGHT_AREA_SIZE_X":32,"LIGHT_AREA_SIZE_Z":32})
    call("set_area_light_shape",save_id=lamp,shape="disk")
    for name,p,col,power in (("warm key",[-26,-18,38],"#FFD4AD",1.4),
                             ("cool fill",[-24,30,28],"#9DBDFF",.55),
                             ("warm rim",[12,18,42],"#F4C38D",1.0)):
        create("point_light",name,xyz(at(p))|{"LIGHT_RANGE":120,"LIGHT_COLOR":col,"LIGHT_STRENGTH":power,"LIGHT_VOLUME_STRENGTH":0})
    camera=create("camera","walk profile",{"CAM_FOV":42})
    for f in (0,20,36):
        aim(camera,f,[-62,-4,23],[0,8,16])
    call("select_timelines",save_ids=[actor])
    pose(0)
    return actor,parts,legs,feet,eye,camera,neutral,floor_top,floor_bottom,destination,destination_base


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



def planned_scene(label,origin,start,step,distance):
    actor,parts,legs,feet,eye,camera,neutral,floor_top,floor_bottom,destination_marker,destination_base=scene(label,origin,distance)
    ground=origin[2]
    receiver=create("character","waiting receiver",xyz([origin[0],origin[1]+distance+12,ground])|{"ROT_Z":180,"RGB_MUL":"#85A0C4"})
    _,receiver_parts=part_ids(receiver)
    receiver_eye=controller("receiver head forward origin",[0,0,5],receiver_parts["head"])
    receiver_front=controller("receiver head forward marker",[0,4,5],receiver_parts["head"])
    receiver_feet=[controller("receiver sole "+name,[0,0,-6],receiver_parts[name]) for name in ("left_leg","right_leg")]
    stop_camera=create("camera","meeting two-shot",{"CAM_FOV":42})
    for f in (0,start+step*3,start+step*3+6):
        aim(stop_camera,f,[origin[0]-54,origin[1]+distance+8,ground+24],
            [origin[0],origin[1]+distance+6,ground+16])
        key(stop_camera,f,{"VISIBLE":False})
    pose(0)
    assert dot(unit(sub(world(receiver_front),world(receiver_eye))),[0,-1,0])>.95
    receiver_root=world(receiver)
    receiver_sole=[world(sid) for sid in receiver_feet]
    assert all(abs(p[2]-ground)<1e-5 for p in receiver_sole)
    key(actor,0,xyz([origin[0],origin[1],ground-.25]))
    axes=[controller("root unit axis "+str(i),[int(j==i) for j in range(3)],actor) for i in range(3)]
    targets=[]
    poles=[]
    for i,leg in enumerate(legs):
        p=[neutral[i][0]+origin[0],neutral[i][1]+origin[1],ground]
        target=controller("explicit sole target "+str(i),p)
        pole=controller("explicit forward knee pole "+str(i),[p[0]+.1,origin[1]+6,ground+6])
        targets.append(target)
        poles.append(pole)
        key(leg,0,{"ROT_X":45})
        pose(0)
        info=call("configure_ik",save_id=leg,frame=0,ik_target_save_id=target,
                  ik_pole_save_id=pole,ik_blend=1,ik_angle_offset=0)
        assert info["ik_supported"] and info["ik_modifier_save_id"],info
    for f in (0,20,36):
        aim(camera,f,[-62+origin[0],-4+origin[1],23+ground],
            [origin[0],origin[1]+distance/2,ground+16])
    call("select_timelines",save_ids=[actor])
    pose(start)
    def floor_geometry():
        points=[world(sid) for sid in floor_top]
        expected=[[origin[0]+x,origin[1]+8+y,ground] for x,y in ((-48,-64),(48,-64),(-48,64),(48,64))]
        assert all(math.dist(a,b)<1e-5 for a,b in zip(points,expected)),("native walkway upper cube vertices",points,expected)
        bottom=world(floor_bottom)
        assert math.dist(bottom,[origin[0],origin[1]+8,ground-4])<1e-5,("native walkway underside",bottom)
        marker=world(destination_marker)
        bottom_marker=world(destination_base)
        assert math.dist(marker,[origin[0],origin[1]+distance+8,ground+.25])<1e-5,(marker,origin,distance)
        assert math.dist(bottom_marker,[origin[0],origin[1]+distance+8,ground+.01])<1e-5,(bottom_marker,marker)
        return {"top_corners":points,"underside":bottom,"destination_center":marker,"destination_lower_face":bottom_marker,
                "top_z":ground,"xmin":origin[0]-48,"xmax":origin[0]+48,"ymin":origin[1]+8-64,"ymax":origin[1]+8+64}

    pose(start)
    floor_evidence=floor_geometry()
    original,count=save()
    original_bytes=original.read_bytes()
    ids=[actor,parts["body"],parts["left_arm"],parts["right_arm"],*legs,*feet,*targets,*poles,*axes]
    names=("rig","body","left-arm","right-arm","left-leg","right-leg","left-sole","right-sole",
           "left-target","right-target","left-pole","right-pole","axis-x","axis-y","axis-z")
    arguments=dict(zip(names,ids))
    scalar={"start-frame":start,"step-frames":step,"settle-frames":6,"distance":distance,"ground-z":ground}

    def snapshot():
        return state(),call("get_timelines",save_ids=ids,include_keyframes=True,include_children=False),[call("configure_ik",save_id=leg) for leg in legs]

    def run_plan(output,overrides=None,positive=True):
        command=[sys.executable,str(opts.planner.resolve()),"--port",str(opts.disposable_editor),"--output",str(output)]
        for k,v in (arguments|scalar|(overrides or {})).items():
            command.extend(("--"+k,str(v)))
        before=snapshot()
        result=subprocess.run(command,capture_output=True,text=True,timeout=180)
        assert snapshot()==before,("planner mutated actual native scene",result.stdout,result.stderr)
        if positive:
            assert result.returncode==0 and output.is_file(),(result.stdout,result.stderr)
            return json.loads(output.read_text())
        assert result.returncode!=0 and not output.exists() and result.stderr,(result.stdout,result.stderr)
        return result.stderr.strip()

    path_a=root/(label+"-plan-original.json")
    path_b=root/(label+"-plan-repeat.json")
    plan=run_plan(path_a)
    assert run_plan(path_b)==plan and path_a.read_bytes()==path_b.read_bytes()
    assert plan["read_only"] and plan["kind"]=="native_human_grounded_approach"
    errors={}
    for name,overrides in (("missing",{"left-target":"missing-save-id"}),
                            ("duplicate",{"right-target":targets[0]}),
                            ("swapped-legs",{"left-leg":legs[1],"right-leg":legs[0]}),
                            ("wrong-sole",{"left-sole":feet[1],"right-sole":feet[0]}),
                            ("wrong-frame",{"start-frame":start+1}),
                            ("unreachable",{"distance":32}),
                            ("nonfinite",{"ground-z":"nan"})):
        errors[name]=run_plan(root/(label+"-reject-"+name+".json"),overrides,False)
    before=snapshot()
    occupied=subprocess.run([sys.executable,str(opts.planner.resolve()),"--port",str(opts.disposable_editor),
                             "--output",str(path_a),*[v for k,p in (arguments|scalar).items() for v in ("--"+k,str(p))]],
                            capture_output=True,text=True,timeout=180)
    assert occupied.returncode!=0 and snapshot()==before and path_a.read_bytes()==path_b.read_bytes()
    assert original.read_bytes()==original_bytes

    destination=root/(label+"-application-copy")
    saved=call("project_action",action="save_as",name=label+"-application-copy",folder=str(destination))
    assert saved["saved"],saved
    copy=Path(call("get_app_state")["project_file"])
    assert copy.parent.resolve()==destination.resolve() and copy!=original and original.read_bytes()==original_bytes
    pose(start)
    assert floor_geometry()==floor_evidence
    applied_plan=run_plan(root/(label+"-plan-copy.json"))
    for key_name in ("keyframe_tracks","predicted_integer_samples","support_windows","leg_lengths"):
        assert plan[key_name]==applied_plan[key_name],(key_name,plan[key_name],applied_plan[key_name])
    planned_end=applied_plan["end_frame"]
    approach_end=applied_plan["approach_end_frame"]
    assert planned_end==start+step*3+6 and approach_end==start+step*3
    tracks=applied_plan["keyframe_tracks"]
    expected=[actor,parts["left_arm"],parts["right_arm"],parts["body"],targets[0],poles[0],targets[1],poles[1]]
    assert [track["save_id"] for track in tracks]==expected
    steps=[]
    for track in tracks:
        sid=track["save_id"]
        allowed=({"ROT_X"} if sid in (parts["left_arm"],parts["right_arm"]) else
                 {"ROT_X","ROT_Z"} if sid==parts["body"] else {"POS_X","POS_Y","POS_Z"})
        frames=track["keyframes"]
        assert 2<=len(frames)<=16 and frames[0]["frame"]==start and frames[-1]["frame"]==planned_end
        assert all(a["frame"]<b["frame"] for a,b in zip(frames,frames[1:]))
        for frame in frames:
            assert type(frame["frame"]) is int and set(frame["values"])==allowed|{"TRANSITION"}
            assert frame["values"]["TRANSITION"]=="linear"
            assert all(math.isfinite(frame["values"][n]) and frame["values"][n]==persisted_number(frame["values"][n]) for n in allowed)
        steps.append({"tool":"set_keyframes","arguments":{"save_id":sid,"keyframes":frames,"include_values":True}})
    assert all(step["tool"]=="set_keyframes" for step in steps)
    batch=call("batch_execute",steps=steps,rollback_on_error=True)
    assert batch["ok"] and batch["completed_steps"]==len(steps),batch
    for result,step_call in zip(batch["results"],steps):
        assert result["tool"]=="set_keyframes" and not result["isError"]
        native=json.loads(result["result"]["content"][0]["text"])
        assert native["save_id"]==step_call["arguments"]["save_id"] and native["completed"]==len(step_call["arguments"]["keyframes"]),native
        assert [row["frame"] for row in native["keyframes"]]==[row["frame"] for row in step_call["arguments"]["keyframes"]]
    pose(start)
    rendered_path,numeric=save()
    assert rendered_path==copy and original.read_bytes()==original_bytes
    rendered_bytes=rendered_path.read_bytes()

    predictions={row["frame"]:row for row in applied_plan["predicted_integer_samples"]}
    assert list(predictions)==list(range(start,planned_end+1))
    def record(f):
        row=frame_record(f,actor,legs,feet)
        row["legs"]=[]
        expected=predictions[f]
        assert math.dist(row["root"],expected["root"])<1e-5,(f,row,expected)
        for i,leg in enumerate(legs):
            info=call("configure_ik",save_id=leg)
            joints=info["ik_solved_joints_world"]
            target=world(targets[i])
            pole=world(poles[i])
            est=expected["legs"][i]
            assert math.dist(target,est["target"])<1e-5 and math.dist(pole,est["pole"])<1e-5,(f,i,target,pole,est)
            assert math.dist(joints[0],est["hip"])<1e-5,(f,i,joints[0],est["hip"])
            residual=math.dist(joints[2],target)
            sole=math.dist(row["soles"][i],joints[2])
            assert residual<.005 and sole<1e-5,(f,i,residual,sole,joints,target,row)
            assert all(abs(math.dist(a,b)-6)<.005 for a,b in zip(joints,joints[1:])),joints
            row["legs"].append({"target":target,"pole":pole,"joints":joints,"target_residual":residual,"sole_residual":sole})
        row["arm_pitch"]=[call("get_timeline",save_id=parts[n])["values"].get("ROT_X",0) for n in ("left_arm","right_arm")]
        body=call("get_timeline",save_id=parts["body"])["values"]
        row["body_pitch_roll"]=[body.get("ROT_X",0),body.get("ROT_Z",0)]
        assert any(abs(p[2]-floor_evidence["top_z"])<.005 for p in row["soles"]) and all(p[2]>floor_evidence["top_z"]-.005 for p in row["soles"]),row
        assert all(floor_evidence["xmin"]<p[0]<floor_evidence["xmax"] and floor_evidence["ymin"]<p[1]<floor_evidence["ymax"] for p in row["soles"]),("sole outside actual native walkway",row)
        return row

    records=[record(f) for f in range(start,planned_end+1)]
    measured=[]
    for window in applied_plan["support_windows"]:
        i=feet.index(window["sole_save_id"])
        positions=[r["soles"][i] for r in records if window["start_frame"]<=r["frame"]<=window["end_frame"]]
        assert positions
        drift=max(math.dist(p[:2],positions[0][:2]) for p in positions)
        error=max(math.dist(p,window["target"]) for p in positions)
        assert drift<window["max_sampled_world_pivot_drift"] and error<window["max_endpoint_error"],(window,drift,error)
        measured.append(window|{"actual_max_xy_drift":drift,"actual_max_endpoint_error":error})
    for i,f in ((0,start+step//2),(1,start+step+step//2),(0,start+2*step+step//2)):
        assert abs(records[f-start]["soles"][i][2]-ground-2)<.005,(i,f,records[f-start])
    assert all(records[i+1]["root"][1]>=r["root"][1] for i,r in enumerate(records[:-1]))
    assert records[0]["root"]==[origin[0],origin[1],ground-.25] and records[-1]["root"]==[origin[0],origin[1]+distance,ground-.25]
    assert all(r["root"]==records[-1]["root"] and r["arm_pitch"]==[0,0] and r["body_pitch_roll"]==[0,0] for r in records if r["frame"]>=approach_end)
    pose(start)
    before=state()
    motion=call("sample_timeline_motion",save_ids=feet,frames=list(range(start,planned_end+1)),
                check_foot_slide=True,ground_z=ground,contact_tolerance=.01,foot_slide_threshold=.01,
                speed_spike_threshold=0,jerk_spike_threshold=0)
    assert state()==before and motion["frame_count"]==len(records),motion
    for i,report in enumerate(motion["timelines"]):
        assert report["save_id"]==feet[i] and not report["foot_slides"],report
        assert all(math.dist(s["world_pos"],r["soles"][i])<1e-5 for s,r in zip(report["samples"],records))
    frames=[start,start+step//2,start+step,start+step+step//2,start+2*step,
            start+2*step+step//2,approach_end,approach_end+3,planned_end]
    images,framing=take_frames(camera,frames,label+"-planned",eye,feet)
    assert len({digest(images[f]) for f in frames[:7]})==7 and images[approach_end]==images[approach_end+3]==images[planned_end]
    marker_framing={}
    for f in (start,approach_end,planned_end):
        pose(f)
        before=state()
        framing_result=call("get_camera_framing",camera_save_id=camera,target_save_ids=[destination_marker],width=width,height=height)
        assert len(framing_result["targets"])==1 and framing_result["targets"][0]["status"]=="in_frame" and framing_result["targets"][0]["safe90"],framing_result
        assert state()==before
        marker_framing[f]=framing_result
    make_sheet(images,frames,label+"-planned-contact-sheet")
    verify_reopen(rendered_path,rendered_bytes,actor,camera,frames,images,legs,feet,records,label+"-planned")
    assert floor_geometry()==floor_evidence
    for f in range(start,planned_end+1):
        actual=record(f)
        prior=records[f-start]
        assert actual["arm_pitch"]==prior["arm_pitch"] and actual["body_pitch_roll"]==prior["body_pitch_roll"]
        assert all(math.dist(a,b)<1e-5 for a,b in zip(actual["soles"],prior["soles"]))
        for a,b in zip(actual["legs"],prior["legs"]):
            assert all(math.dist(j,k)<1e-5 for j,k in zip(a["joints"],b["joints"]))
    assert original.read_bytes()==original_bytes and rendered_path.read_bytes()==rendered_bytes
    report={"label":label,"original_sha256":digest(original_bytes),"copy_sha256":digest(rendered_bytes),
            "canonical_fields":numeric,"rejections":errors,"samples":records,"support_windows":measured,
            "motion":motion,"framing":framing,"native_floor_geometry":floor_evidence,"destination_framing":marker_framing,
            "rgb_sha256":{f:digest(images[f]) for f in frames}}
    (root/(label+"-planner-review.json")).write_text(json.dumps(report,indent=2)+"\n")
    print("native plan "+json.dumps({"label":label,"sample_count":len(records),"support_windows":measured}),flush=True)

    points=[eye,receiver_eye]+feet+receiver_feet
    groups={actor:list(parts.values())+[actor],receiver:list(receiver_parts.values())+[receiver]}
    shot_frames=[start,start+step+step//2,approach_end,planned_end]
    meetings={}
    stop_images={}
    for f in range(start,planned_end+1):
        pose(f)
        assert world(receiver)==receiver_root and [world(sid) for sid in receiver_feet]==receiver_sole
        assert world(actor)[1]<=receiver_root[1]-12+1e-5
    for f in shot_frames:
        pose(f)
        chosen=camera if f<approach_end else stop_camera
        before=state()
        native_framing=call("get_camera_framing",camera_save_id=chosen,target_save_ids=points,width=width,height=height)
        assert [row["save_id"] for row in native_framing["targets"]]==points
        assert all(row["status"]=="in_frame" and row["safe90"] for row in native_framing["targets"]),native_framing
        assert state()==before
        shot,meta=preview(chosen,f,f"meeting-{f:02d}")
        repeat,_=preview(chosen,f,f"meeting-repeat-{f:02d}")
        assert repeat==shot
        stop_images[f]=shot
        visibility={}
        for sid,group in groups.items():
            for child in group:
                call("set_timeline_flags",save_id=child,hide=True)
            pose(f)
            hidden,_=preview(chosen,f,f"meeting-hidden-{f:02d}-{sid}")
            for child in group:
                call("set_timeline_flags",save_id=child,hide=False)
            pose(f)
            restored,_=preview(chosen,f,f"meeting-restored-{f:02d}-{sid}")
            assert restored==shot
            count=changed(shot,hidden)
            assert count>96,(f,sid,count)
            visibility[sid]=count
        meetings[f]={"camera":chosen,"framing":native_framing,"visibility":visibility,"preview":meta,
                     "root_separation_y":receiver_root[1]-world(actor)[1]}
    assert stop_images[approach_end]==stop_images[planned_end]
    pose(approach_end)
    cut=call("check_shot_continuity",subject_a_save_id=actor,subject_b_save_id=receiver,
             camera_a_save_id=camera,camera_b_save_id=stop_camera)
    assert not cut["crossed_180_axis"] and cut["camera_angle_change_deg"]<90,cut
    assert original.read_bytes()==original_bytes and rendered_path.read_bytes()==rendered_bytes
    assert call("project_action",action="open",path=str(rendered_path))["loaded"]
    call("select_timelines",save_ids=[actor])
    for f in shot_frames:
        pose(f)
        actual,_=preview(meetings[f]["camera"],f,f"meeting-reopened-{f:02d}")
        assert actual==stop_images[f]
        assert world(receiver)==receiver_root and [world(sid) for sid in receiver_feet]==receiver_sole
        prior=records[f-start]
        assert math.dist(world(actor),prior["root"])<1e-5
        assert all(math.dist(world(sid),p)<1e-5 for sid,p in zip(feet,prior["soles"]))
    assert original.read_bytes()==original_bytes and rendered_path.read_bytes()==rendered_bytes
    rows=[]
    for f in range(0,len(shot_frames),2):
        for y in range(height):
            rows.append(b"".join(stop_images[j][y*width*3:(y+1)*width*3] for j in shot_frames[f:f+2]))
    write_png(root/"meeting-contact-sheet.png",width*2,height*2,rows)
    (root/"meeting-review.json").write_text(json.dumps({"frames":meetings,"continuity":cut,
          "receiver_root":receiver_root,"receiver_sole_pivots":receiver_sole,
          "support_windows":measured,"samples":records,
          "motion_scope":"native sampled world sole pivots, root and joint positions; not physical contact or center of mass",
          "aesthetic_review":"requires inspection of actual approach and stop shots"},indent=2)+"\n")
    print("native human approach and settled meeting two-shot verified",flush=True)

    samples=sorted(set(range(start,planned_end+1))|{approach_end-.5}|{approach_end+i/4 for i in range(25)})
    settle_frames=[approach_end,approach_end+3,planned_end]
    def settle_record(f,diagnostic=False):
        row=frame_record(f,actor,legs,feet)
        row["legs"]=[]
        for i,leg in enumerate(legs):
            info=call("configure_ik",save_id=leg)
            joints=info["ik_solved_joints_world"]
            target=world(targets[i])
            pole=world(poles[i])
            residual=math.dist(joints[2],target)
            if not diagnostic:
                assert residual<.005,(f,i,joints,target,row)
            assert math.dist(row["soles"][i],joints[2])<1e-5,(f,i,joints,target,row)
            assert all(abs(math.dist(a,b)-6)<.005 for a,b in zip(joints,joints[1:])),joints
            direction=unit(sub(joints[2],joints[0]))
            along=dot(sub(joints[1],joints[0]),direction)
            closest=add(joints[0],[along*n for n in direction])
            row["legs"].append({"joints":joints,"target":target,"pole":pole,"residual":residual,
                                "knee_offset_from_endpoint_line":math.dist(joints[1],closest)})
        assert world(receiver)==receiver_root and [world(sid) for sid in receiver_feet]==receiver_sole
        return row

    def authored_at_stop():
        pose(approach_end)
        listed=call("list_timelines")
        ids=sorted(row["save_id"] for row in listed["timelines"])
        results={}
        for offset in range(0,len(ids),32):
            values=call("get_timelines",save_ids=ids[offset:offset+32],include_keyframes=True,include_children=False)
            for row in values["timelines"]:
                obj={k:v for k,v in row.items() if k not in ("id","selected","world_pos")}
                obj["keyframes"]=[{k:v for k,v in keyframe.items() if k not in ("id","selected")}
                                  for keyframe in row["keyframes"]]
                results[row["save_id"]]=obj
        assert sorted(results)==ids
        return results

    a_rows={f:settle_record(f) for f in samples}
    a_images={f:preview(stop_camera,f,f"settle-a-{f:02d}")[0] for f in settle_frames}
    assert a_images[approach_end]==a_images[planned_end]
    assert rendered_path.read_bytes()==rendered_bytes and original.read_bytes()==original_bytes
    prior_authored=authored_at_stop()
    variant_dir=root/"meeting-settle-variant"
    answer=call("project_action",action="save_as",name="meeting-settle-variant",folder=str(variant_dir))
    assert answer["saved"],answer
    variant=Path(call("get_app_state")["project_file"])
    assert variant.parent.resolve()==variant_dir.resolve() and variant!=rendered_path
    pose(approach_end)
    assert authored_at_stop()==prior_authored
    base_row=prior_authored[actor]
    expected=json.loads(json.dumps(prior_authored))
    expected_key=next(k for k in expected[actor]["keyframes"] if k["frame"]==planned_end)
    assert expected_key["values"]["POS_Z"]==ground-.25
    expected_key["values"]["POS_Z"]=ground-.02
    key(actor,planned_end,{"POS_Z":ground-.02})
    assert authored_at_stop()==expected,(expected[actor],authored_at_stop()[actor])
    assert rendered_path.read_bytes()==rendered_bytes and original.read_bytes()==original_bytes
    b_rows={f:settle_record(f,diagnostic=True) for f in samples}
    violations=[]
    for f in samples:
        a=a_rows[f]
        b=b_rows[f]
        if f<=approach_end:
            assert a==b,(f,a,b)
            continue
        expected_z=ground-.25+.23*(f-approach_end)/(planned_end-approach_end)
        assert math.dist(b["root"],[a["root"][0],a["root"][1],expected_z])<1e-5,(f,b)
        for i in range(2):
            assert b["legs"][i]["target"]==a["legs"][i]["target"] and b["legs"][i]["pole"]==a["legs"][i]["pole"]
            error=b["legs"][i]["residual"]
            sole_error=math.dist(b["soles"][i],b["legs"][i]["target"])
            drift=math.dist(b["soles"][i][:2],b_rows[approach_end]["soles"][i][:2])
            height_error=abs(b["soles"][i][2]-ground)
            if max(error,sole_error,drift,height_error)>=.005:
                violations.append({"frame":f,"leg":i,"target_residual":error,"sole_error":sole_error,
                                   "xy_drift":drift,"height_error":height_error})
    for i in range(2):
        assert b_rows[planned_end]["legs"][i]["knee_offset_from_endpoint_line"]<a_rows[planned_end]["legs"][i]["knee_offset_from_endpoint_line"]-.5
    b_images={}
    for f in settle_frames:
        pose(f)
        native_framing=call("get_camera_framing",camera_save_id=stop_camera,target_save_ids=points,width=width,height=height)
        assert all(r["status"]=="in_frame" and r["safe90"] for r in native_framing["targets"])
        b_images[f],_=preview(stop_camera,f,f"settle-b-{f:02d}")
        repeat,_=preview(stop_camera,f,f"settle-b-repeat-{f:02d}")
        assert repeat==b_images[f]
    assert b_images[approach_end]==a_images[approach_end] and b_images[planned_end]!=a_images[planned_end]
    assert call("project_action",action="save")["saved"]
    saved_variant=variant.read_bytes()
    assert rendered_path.read_bytes()==rendered_bytes and original.read_bytes()==original_bytes
    assert call("project_action",action="open",path=str(variant))["loaded"]
    call("select_timelines",save_ids=[actor])
    assert authored_at_stop()==expected
    for f in samples:
        actual=settle_record(f,diagnostic=True)
        prior=b_rows[f]
        assert math.dist(actual["root"],prior["root"])<1e-5
        assert all(math.dist(a,b)<1e-5 for a,b in zip(actual["soles"],prior["soles"]))
        for a,b in zip(actual["legs"],prior["legs"]):
            assert all(math.dist(j,k)<1e-5 for j,k in zip(a["joints"],b["joints"]))
    for f in settle_frames:
        pose(f)
        actual,_=preview(stop_camera,f,f"settle-b-reopened-{f:02d}")
        assert actual==b_images[f]
    assert variant.read_bytes()==saved_variant and rendered_path.read_bytes()==rendered_bytes and original.read_bytes()==original_bytes
    rows=[]
    for f in settle_frames:
        for y in range(height):
            rows.append(a_images[f][y*width*3:(y+1)*width*3]+b_images[f][y*width*3:(y+1)*width*3])
    write_png(root/"settle-ab.png",width*2,height*3,rows)
    (root/"settle-ab.json").write_text(json.dumps({"samples":samples,"a":a_rows,"b":b_rows,
          "frames":settle_frames,"a_rgb_sha256":{f:digest(a_images[f]) for f in settle_frames},
          "b_rgb_sha256":{f:digest(b_images[f]) for f in settle_frames},
          "original_sha256":digest(rendered_bytes),"variant_sha256":digest(saved_variant),
          "violations":violations,"strict_limit":.005,
          "scope":"sampled pivot support and knee offset from endpoint line; not physical balance or continuous contact",
          "aesthetic_review":"compare actual renders"},indent=2)+"\n")
    print("native settling residual diagnostic "+json.dumps({"violations":violations,"sample_count":len(samples)}),flush=True)
    assert not violations,violations
    print("native meeting settling rise preserved sampled planted pivots and authored approach",flush=True)




planned_scene("meeting-approach",(0,0,0),0,10,16)
print("native read-only human walk planner exact source, disposable application, support, renders and reopen verified",flush=True)
