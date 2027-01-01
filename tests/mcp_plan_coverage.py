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

parser=argparse.ArgumentParser(description="native read-only dialogue coverage planner")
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


def coverage_scene(label,origin,axis,side_sign,frame,resolution):
    global width,height
    width,height=resolution
    normal=[-axis[1]*side_sign,axis[0]*side_sign,0]
    def at(x,y,z):
        return [origin[i]+axis[i]*x+normal[i]*y+(z if i==2 else 0) for i in range(3)]

    call("project_action",action="new",name=label,folder=str(root/label))
    call("set_playback",tempo=24,marker=0,playing=False)
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#8492A2",
         sky_color="#172536",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,brightness=1)
    actors=[]
    model_ids=[]
    eyes=[]
    forwards=[]
    backwards=[]
    wide=[]
    singles=[]
    feet=[]
    for i,x in enumerate((-12,12)):
        facing=[axis[j]*(1 if i==0 else -1) for j in range(3)]
        yaw=math.degrees(math.atan2(facing[0],facing[1]))
        actor=create("character","courier" if i==0 else "recipient",
                     canonical(xyz(at(x,0,0))|{"ROT_Z":yaw,"RGB_MUL":"#FFE3B5" if i==0 else "#85A0C4"}))
        _,parts=part_ids(actor)
        head=parts["head"]
        eye=controller("eye-line "+str(i),[0,0,5],head)
        front=controller("head-forward "+str(i),[0,4,5],head)
        back=controller("head-back "+str(i),[0,-4,5],head)
        top=controller("head upper proxy "+str(i),[0,0,8],head)
        sides=[controller("head lateral proxy "+str(i)+str(j),[dx,0,6],head)
               for j,dx in enumerate((-4,4))]
        shoulders=[parts["left_arm"],parts["right_arm"]]
        chest=controller("chest proxy "+str(i),[0,0,-4],parts["body"])
        soles=[controller("native sole "+str(i)+name,[0,0,-6],parts[name]) for name in ("left_leg","right_leg")]
        key(head,frame,{"ROT_X":-4 if i==0 else 5})
        key(shoulders[0],frame,{"ROT_X":-16 if i==0 else 8})
        key(shoulders[1],frame,{"ROT_X":4 if i==0 else -9})
        actors.append(actor)
        geometry_ids=[actor,*parts.values()]
        descendants={child["save_id"] for child in call("get_timeline",save_id=actor)["children"]}
        assert len(set(geometry_ids))==len(geometry_ids) and set(parts.values())<=descendants,(geometry_ids,descendants)
        model_ids.append(geometry_ids)
        eyes.append(eye)
        forwards.append(front)
        backwards.append(back)
        feet.extend(soles)
        wide.append([top,*sides,*shoulders,*soles])
        singles.append([top,*sides,*shoulders,chest])
    block("slate platform",at(0,0,-2),(15,15,.25),"#3E4C5A")
    wall=block("distant rear wall",at(0,-160,30),(20,.4,4),"#304255")
    key(wall,0,{"ROT_Z":-math.degrees(math.atan2(axis[1],axis[0]))})
    for x in (-36,36):
        block("rear pillar",at(x,-28,24),(.8,.6,3),"#43576A")
    prop=block("conversation case",at(0,-4,5),(.25,.22,.25),"#D9AC64")
    area=create("area_light","soft overhead practical",canonical(xyz(at(-12,12,58))|{"ROT_X":90,
        "LIGHT_RANGE":140,"LIGHT_STRENGTH":.27,"LIGHT_VOLUME_STRENGTH":0,"LIGHT_COLOR":"#FFD5A8",
        "LIGHT_AREA_SIZE_X":32,"LIGHT_AREA_SIZE_Z":32}))
    call("set_area_light_shape",save_id=area,shape="disk")
    for name,x,y,z,color,strength in (("warm key",-26,24,38,"#FFD4AD",1.4),
                                      ("cool fill",24,36,28,"#9DBDFF",.42),
                                      ("warm rim",10,-18,42,"#F4C38D",1.0)):
        create("point_light",name,canonical(xyz(at(x,y,z))|{"LIGHT_RANGE":120,"LIGHT_STRENGTH":strength,
            "LIGHT_COLOR":color,"LIGHT_VOLUME_STRENGTH":0}))
    reference=create("camera","tight initial framing",{"CAM_FOV":18})
    aim(reference,frame,at(-12,28,16),at(-12,0,16))
    pose(frame)
    assert all(abs(world(sid)[2]-origin[2])<1e-5 for sid in feet)
    face_evidence=[]
    for i in range(2):
        desired=unit(sub(world(actors[1-i]),world(actors[i])))
        actual=unit(sub(world(forwards[i]),world(eyes[i])))
        assert dot(actual,desired)>.95,(desired,actual)
        face_evidence.append({"desired":desired,"native_forward":actual,"dot":dot(actual,desired)})
    print("native dialogue inward face proxies "+json.dumps({"label":label,"actors":face_evidence}),flush=True)
    coincident=controller("degenerate line control",world(actors[0]))
    call("select_timelines",save_ids=actors)
    pose(frame)
    assert check_authored_precision()>0
    assert call("project_action",action="save")["saved"]
    original=Path(call("get_app_state")["project_file"])
    original_bytes=original.read_bytes()
    ids=list(dict.fromkeys([*actors,*eyes,*forwards,*wide[0],*wide[1],*singles[0],*singles[1]]))

    arguments={"reference-camera":reference,"frame":frame,"side":"positive" if side_sign>0 else "negative",
               "width":width,"height":height,"wide-fov":42,"single-fov":32,"fit-fraction":.8,"look-room":.12,
               "eye-y":.36,"single-angle":55,
               "a-axis":actors[0],"b-axis":actors[1],"a-eye":eyes[0],"b-eye":eyes[1],
               "a-forward":forwards[0],"b-forward":forwards[1],
               "a-wide-marker":wide[0],"b-wide-marker":wide[1],"a-single-marker":singles[0],"b-single-marker":singles[1]}

    def native_snapshot():
        return state(),call("get_timelines",save_ids=ids,include_keyframes=True,include_children=False)

    def command(output,overrides=None):
        args=[sys.executable,str(opts.planner.resolve()),"--port",str(opts.disposable_editor),"--output",str(output)]
        for k,v in (arguments|(overrides or {})).items():
            for item in v if isinstance(v,list) else [v]:
                args.extend(["--"+k,str(item)])
        return args

    def run_plan(output,overrides=None,positive=True):
        before=native_snapshot()
        result=subprocess.run(command(output,overrides),capture_output=True,text=True,timeout=180)
        assert native_snapshot()==before,("planner changed native state",result.stdout,result.stderr)
        if positive:
            assert result.returncode==0 and output.is_file(),(result.stdout,result.stderr)
            return json.loads(output.read_text())
        assert result.returncode!=0 and not output.exists() and result.stderr,(result.stdout,result.stderr)
        return result.stderr.strip()

    initial_framing=call("get_camera_framing",camera_save_id=reference,target_save_ids=wide[0]+wide[1],
                         width=width,height=height)
    assert any(r["status"]=="outside_frame" for r in initial_framing["targets"]),initial_framing
    initial,_=preview(reference,frame,label+"-before")
    initial_repeat,_=preview(reference,frame,label+"-before-repeat")
    assert initial==initial_repeat
    output=root/(label+"-plan-original.json")
    repeat=root/(label+"-plan-repeat.json")
    plan=run_plan(output)
    assert run_plan(repeat)==plan and output.read_bytes()==repeat.read_bytes()
    assert plan["read_only"] and plan["kind"]=="dialogue_coverage"
    rejections={}
    for name,overrides in (("missing",{"a-eye":"missing-save-id"}),
                            ("duplicate",{"a-wide-marker":[wide[0][0]]*3}),
                            ("wrong-frame",{"frame":frame+1}),
                            ("degenerate-axis",{"b-axis":coincident}),
                            ("backward-face",{"a-forward":backwards[0]}),
                            ("invalid-room",{"look-room":.4}),
                            ("nonfinite-fov",{"wide-fov":"nan"})):
        rejections[name]=run_plan(root/(label+"-reject-"+name+".json"),overrides,False)
    before=native_snapshot()
    occupied=subprocess.run(command(output),capture_output=True,text=True,timeout=180)
    assert occupied.returncode!=0 and native_snapshot()==before and output.read_bytes()==repeat.read_bytes()
    assert original.read_bytes()==original_bytes

    destination=root/(label+"-coverage-copy")
    saved=call("project_action",action="save_as",name=label+"-coverage-copy",folder=str(destination))
    assert saved["saved"],saved
    copy=Path(call("get_app_state")["project_file"])
    assert copy.parent.resolve()==destination.resolve() and copy!=original and original.read_bytes()==original_bytes
    pose(frame)
    applied=run_plan(root/(label+"-plan-copy.json"))
    for name in ("shots","continuity","line_save_ids","eye_save_ids","native_clip"):
        assert applied[name]==plan[name],(name,applied[name],plan[name])
    assert [x["shot"] for x in plan["shots"]]==["master","single-a","single-b"]

    cameras=[]
    for row in applied["shots"]:
        cam=create("camera",row["shot"],{"CAM_FOV":row["vertical_fov"]})
        aim(cam,frame,row["position"],row["target"])
        cameras.append(cam)
    master=applied["shots"][0]
    offset=sub(master["position"],origin)
    reflect=add(master["position"],[-2*dot(offset,normal)*n for n in normal])
    opposite=create("camera","crossed line control",{"CAM_FOV":master["vertical_fov"]})
    aim(opposite,frame,reflect,master["target"])
    assert call("select_timelines",save_ids=[coincident])["selected_count"]==1
    pose(frame)
    focus_position=world(coincident)

    def check_focus():
        assert call("get_app_state")["selected_save_ids"]==[coincident]
        assert world(coincident)==focus_position

    check_focus()
    numeric=check_authored_precision()
    assert call("project_action",action="save")["saved"]
    source=copy.read_bytes()
    stable=0
    zooms=[json.loads(source)["project"]["work_camera"]["zoom"]]
    for attempt in range(12):
        time.sleep(1)
        assert call("project_action",action="save")["saved"]
        current=copy.read_bytes()
        zoom=json.loads(current)["project"]["work_camera"]["zoom"]
        zooms.append(zoom)
        if current==source:
            stable+=1
        else:
            before=json.loads(source)
            after=json.loads(current)
            before["project"]["work_camera"]["zoom"]=zoom
            assert before==after,("unexpected scene change while settling native work camera",attempt)
            stable=0
        source=current
        assert original.read_bytes()==original_bytes
        if stable==3:
            break
    assert stable==3,("native work camera did not settle",zooms)
    print("native dialogue work camera settled "+json.dumps({"label":label,"zoom":zooms,
          "exact_saves":stable,"sha256":digest(source)}),flush=True)

    def runtime_state():
        listed=call("list_timelines")
        ids=[row["save_id"] for row in listed["timelines"]]
        details=[]
        for start in range(0,len(ids),32):
            details.extend(call("get_timelines",save_ids=ids[start:start+32],include_keyframes=True,
                                include_children=False)["timelines"])
        return {"app":call("get_app_state"),"scene":listed,"details":details}

    runtime_before=runtime_state()

    def differences(before,after):
        hits=[]
        def short(value):
            if isinstance(value,(list,dict)):
                return {"type":type(value).__name__,"length":len(value)}
            if isinstance(value,str) and len(value)>240:
                return value[:240]+"..."
            return value
        def visit(a,b,path):
            if type(a) is not type(b):
                hits.append({"path":path,"before":short(a),"after":short(b)})
            elif isinstance(a,dict):
                for k in sorted(set(a)|set(b)):
                    if k not in a or k not in b:
                        hits.append({"path":path+[k],"before":short(a.get(k)) if k in a else "<missing>",
                                     "after":short(b.get(k)) if k in b else "<missing>"})
                    else:
                        visit(a[k],b[k],path+[k])
            elif isinstance(a,list):
                if len(a)!=len(b):
                    hits.append({"path":path+["length"],"before":len(a),"after":len(b)})
                for i,(x,y) in enumerate(zip(a,b)):
                    visit(x,y,path+[i])
            elif a!=b:
                hits.append({"path":path,"before":short(a),"after":short(b)})
        visit(before,after,[])
        return {"count":len(hits),"diff":hits[:128]}

    def file_comparison(expected,actual):
        info={"same":expected==actual,"before_sha256":digest(expected),"after_sha256":digest(actual),
              "before_bytes":len(expected),"after_bytes":len(actual)}
        if expected!=actual:
            first=next((i for i,(a,b) in enumerate(zip(expected,actual)) if a!=b),min(len(expected),len(actual)))
            info["first_difference_offset"]=first
            info["before_near_difference"]=expected[max(0,first-96):first+128].decode("utf-8",errors="replace")
            info["after_near_difference"]=actual[max(0,first-96):first+128].decode("utf-8",errors="replace")
            try:
                info["json"]=differences(json.loads(expected),json.loads(actual))
            except (UnicodeError,ValueError) as error:
                info["json_error"]=str(error)
        return info

    def check_sources(stage,save_result=None):
        copy_actual=copy.read_bytes()
        original_actual=original.read_bytes()
        if copy_actual!=source or original_actual!=original_bytes:
            report={"stage":stage,"save_result":save_result,"copy":file_comparison(source,copy_actual),
                    "original":file_comparison(original_bytes,original_actual),
                    "runtime":differences(runtime_before,runtime_state()),"subject_contributions":contributions}
            (root/(label+"-coverage-review.json")).write_text(json.dumps(report,indent=2)+"\n")
            print("native dialogue persistence diagnostic "+json.dumps(report),flush=True)
            raise AssertionError(("native dialogue source changed",stage,report["copy"]["same"],report["original"]["same"]))
        assert copy_actual==source and original_actual==original_bytes

    def native_framing():
        outputs={}
        for cam,row in zip(cameras,applied["shots"]):
            pose(frame)
            before=native_snapshot()
            native=call("get_camera_framing",camera_save_id=cam,
                        target_save_ids=[m["save_id"] for m in row["markers"]],width=width,height=height)
            assert native_snapshot()==before
            assert native["projection"]=="unshaken_perspective" and native["frame"]==frame and native["vertical_fov"]==row["vertical_fov"],native
            assert math.dist(world(cam),row["position"])<1e-5
            for actual,expected in zip(native["targets"],row["markers"]):
                assert actual["save_id"]==expected["save_id"] and actual["status"]=="in_frame" and actual["safe80"],actual
                assert math.dist(actual["uv"],expected["uv"])<1e-4 and abs(actual["optical_depth"]-expected["optical_depth"])<1e-4,(actual,expected)
            outputs[row["shot"]]=native
        eye_order=sorted([t for t in outputs["master"]["targets"] if t["save_id"] in eyes],key=lambda t:t["uv"][0])
        assert [t["save_id"] for t in eye_order]==master["eye_screen_order"]
        for i,key_name in enumerate(("single-a","single-b")):
            row=applied["shots"][i+1]
            eye=next(t for t in outputs[key_name]["targets"] if t["save_id"]==eyes[i])
            assert math.dist(eye["uv"],row["anchor_uv"])<1e-4
            assert abs(eye["uv"][1]-.36)<1e-4
            assert abs(eye["uv"][0]-(.38 if row["partner_screen_side"]=="right" else .62))<1e-4
        return outputs

    def native_continuity():
        output=[]
        for i,j,expected in zip((0,0,1),(1,2,2),applied["continuity"]):
            res=call("check_shot_continuity",subject_a_save_id=actors[0],subject_b_save_id=actors[1],
                     camera_a_save_id=cameras[i],camera_b_save_id=cameras[j])
            assert not res["crossed_180_axis"] and abs(res["camera_angle_change_deg"]-expected["camera_angle_change_deg"])<1e-4,(res,expected)
            assert abs(res["side_shot_a"]-applied["shots"][i]["native_side_prediction"])<1e-4
            assert abs(res["side_shot_b"]-applied["shots"][j]["native_side_prediction"])<1e-4
            output.append(res)
        cross=call("check_shot_continuity",subject_a_save_id=actors[0],subject_b_save_id=actors[1],
                   camera_a_save_id=cameras[0],camera_b_save_id=opposite)
        assert cross["crossed_180_axis"],cross
        opposite_framing=call("get_camera_framing",camera_save_id=opposite,target_save_ids=eyes,width=width,height=height)
        assert all(t["status"]=="in_frame" for t in opposite_framing["targets"])
        order=sorted(opposite_framing["targets"],key=lambda t:t["uv"][0])
        assert [t["save_id"] for t in order]==list(reversed(master["eye_screen_order"]))
        return output,cross,opposite_framing

    metadata=native_framing()
    continuity=native_continuity()
    images={}
    contributions={}

    def visibility():
        return {row["save_id"]:row["hide"] for row in call("list_timelines")["timelines"]}

    def local_changes(a,b,uv):
        x=int(uv[0]*width)
        y=int(uv[1]*height)
        return sum(a[(yy*width+xx)*3:(yy*width+xx)*3+3]!=b[(yy*width+xx)*3:(yy*width+xx)*3+3]
                   for yy in range(max(0,y-6),min(height,y+7)) for xx in range(max(0,x-6),min(width,x+7)))

    for cam,row in zip(cameras+[opposite],applied["shots"]+[{"shot":"opposite"}]):
        name=row["shot"]
        image,meta=preview(cam,frame,label+"-"+name)
        repeat,_=preview(cam,frame,label+"-"+name+"-repeat")
        assert image==repeat
        images[name]=image
        assert image!=initial
        selected=range(2) if name in ("master","opposite") else (0,) if name=="single-a" else (1,)
        for i in selected:
            visible_markers=continuity[2]["targets"] if name=="opposite" else metadata[name]["targets"]
            eye=next(m for m in visible_markers if m["save_id"]==eyes[i])
            check_focus()
            original_flags=visibility()
            hidden_flags={sid:True for sid in model_ids[i]}
            assert all(sid in original_flags and not original_flags[sid] for sid in model_ids[i]),(model_ids[i],original_flags)
            for sid in model_ids[i]:
                actual=call("set_timeline_flags",save_id=sid,hide=True)
                assert actual["save_id"]==sid and actual["hide"] is True,actual
            assert visibility()==(original_flags|hidden_flags),"unrelated timeline hide state changed"
            check_focus()
            pose(frame)
            hidden,_=preview(cam,frame,label+"-"+name+"-without-"+str(i))
            for sid in model_ids[i]:
                actual=call("set_timeline_flags",save_id=sid,hide=original_flags[sid])
                assert actual["save_id"]==sid and actual["hide"]==original_flags[sid],actual
            assert visibility()==original_flags,"original per-timeline hide states were not restored"
            check_focus()
            pose(frame)
            restored,_=preview(cam,frame,label+"-"+name+"-restored-"+str(i))
            assert restored==image,("subject visibility did not restore exact native shot",name,i)
            changed_count=changed(image,hidden)
            local=local_changes(image,hidden,eye["uv"])
            assert changed_count>128 and local>20,(name,i,changed_count,local,eye)
            contributions[name+"-"+str(i)]={"changed_rgb":changed_count,"eye_neighborhood_changed":local,
                                            "hidden_model_nodes":len(model_ids[i])}
    assert len(set(images.values()))==4
    check_focus()
    pose(frame)
    check_sources("before-restored-resave")
    save_result=call("project_action",action="save")
    assert save_result["saved"],save_result
    check_sources("after-restored-resave",save_result)
    rows=[b"".join(images[name][y*width*3:(y+1)*width*3] for name in ("master","single-a","single-b")) for y in range(height)]
    write_png(root/(label+"-coverage-sheet.png"),width*3,height,rows)
    assert call("project_action",action="open",path=str(copy))["loaded"]
    assert call("select_timelines",save_ids=[coincident])["selected_count"]==1
    pose(frame)
    check_focus()
    assert native_framing()==metadata and native_continuity()==continuity
    for cam,name in zip(cameras+[opposite],("master","single-a","single-b","opposite")):
        image,_=preview(cam,frame,label+"-"+name+"-reopened")
        repeat,_=preview(cam,frame,label+"-"+name+"-reopened-repeat")
        assert image==images[name] and repeat==image,(name,"native coverage reopen pixel mismatch")
    check_sources("after-reopen-and-renders")
    report={"label":label,"source_sha256":digest(original_bytes),"copy_sha256":digest(source),"canonical_fields":numeric,
            "rejections":rejections,"initial_framing":initial_framing,"native_framing":metadata,
            "native_continuity":continuity,"subject_contributions":contributions,
            "rgb_sha256":{name:digest(image) for name,image in images.items()}}
    (root/(label+"-coverage-review.json")).write_text(json.dumps(report,indent=2)+"\n")
    print("native dialogue coverage "+json.dumps({"label":label,"contributions":contributions,
          "continuity":continuity[0]}),flush=True)


coverage_scene("landscape-dialogue",(0,0,0),(1,0,0),-1,12,(384,216))
coverage_scene("portrait-rotated-dialogue",(20,-12,3),(.6,.8,0),1,7,(216,384))
print("native read-only dialogue coverage planner exact marker projection, line side, subject contribution and reopen verified",flush=True)
