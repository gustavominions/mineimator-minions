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

parser=argparse.ArgumentParser(description="native two-link IK convergence baseline")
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
]
for c in cases:
    key(actor,c["frame"],{"POS_Z":c["root_z"],"ROT_Z":c["yaw"],"SCA_X":c.get("scale_x",1)})
target_ids=[controller("native endpoint target "+str(i),p) for i,p in enumerate(neutral)]
pole=controller("native pole",[neutral[0][0]+.1,6,6])
for c in cases:
    f=c["frame"]
    pose(f)
    hips=[world(sid) for sid in legs]
    c["hip_reference"]=hips
    for i,hip in enumerate(hips):
        key(target_ids[i],f,xyz(add(hip,c["target_offset"])))
    key(pole,f,xyz(add(hips[0],c["pole_offset"])))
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
legacy=json.loads("""{"near_extension":{"frame":0,"root":[0,0,-0.25],"legs":[{"target":[2,0,0],"pole":[2.1,6,5.75],"joints":[[2,0,11.75],[2.0000036200871865,0.0002636453858862498,5.750000005793499],[2,0.00009288367191875196,-0.24999999177544474]],"sole":[1.999999999999971,0.0000928836701569813,-0.24999999177544563],"endpoint_error":0.25000000903019776,"sole_endpoint_error":1.7620109969687618e-12},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,11.75],[-2,0.0002636755514182596,5.750000005793733],[-2,0.00009288367191875196,-0.24999999177544474]],"sole":[-2,0.00009288365175810651,-0.24999999177544563],"endpoint_error":0.25000000903019776,"sole_endpoint_error":2.0160645470814085e-11}],"rgb_sha256":"bd1d3effc80a783f8b3a6694718b7da074c4d7ca9db8de2d8e8decd0bbc037c1"},"near_extension_reverse_pole":{"frame":5,"root":[0,0,-0.25],"legs":[{"target":[2,0,0],"pole":[2.1,-6,5.75],"joints":[[2,0,11.75],[2.000003620031161,-0.0001707617149012506,5.750000002431056],[2,0.00009288367191875196,-0.24999999177544474]],"sole":[1.9999999999999707,0.00009288367368052254,-0.24999999177544385],"endpoint_error":0.25000000903019776,"sole_endpoint_error":1.7620145952354224e-12},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,11.75],[-2,0.0002636755514182596,5.750000005793733],[-2,0.00009288367191875196,-0.24999999177544474]],"sole":[-2,0.00009288365175810651,-0.24999999177544563],"endpoint_error":0.25000000903019776,"sole_endpoint_error":2.0160645470814085e-11}],"rgb_sha256":"d20c7ec1c13d3c56a0f80635d5d3cf880f7c2feda3bb73fc7e9f410f671dfee9"},"converged_deeper":{"frame":10,"root":[0,0,-2],"legs":[{"target":[2,0,0],"pole":[2.1,6,6],"joints":[[2,0,10],[2.05526977242547,3.3162142372850067,5.000033161641545],[2,0.00009999999923682168,-1.1510792319313623e-12]],"sole":[2,0.00009999999923859804,-1.1519674103510624e-12],"endpoint_error":0.00009999999923682168,"sole_endpoint_error":1.9860273225978185e-15},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,10],[-2,3.3166747898114295,5.00003316624707],[-2,0.00009999999923682168,-1.1510792319313623e-12]],"sole":[-2,0.00009999999923682168,-1.1510792319313623e-12],"endpoint_error":0.00009999999923682168,"sole_endpoint_error":0}],"rgb_sha256":"07cb6d2f704f30ad502bcf2f25e1904d10f3872a4e6583861d20c43836820d1b"},"unreachable":{"frame":15,"root":[0,0,-0.25],"legs":[{"target":[2,4,0],"pole":[2.1,6,5.75],"joints":[[2,0,11.75],[2,1.9335827868258257,6.070100563699136],[2,3.8671655736516515,0.3902011273982726]],"sole":[2,3.8671655736516515,0.3902011273982726],"endpoint_error":0.41219158730641,"sole_endpoint_error":0},{"target":[-2,4,0],"pole":null,"joints":[[-2,0,11.75],[-2,1.9335827868258257,6.070100563699136],[-2,3.8671655736516515,0.3902011273982726]],"sole":[-2,3.8671655736516515,0.3902011273982726],"endpoint_error":0.41219158730641,"sole_endpoint_error":0}],"rgb_sha256":"adb12f79149e92fb1fb21c40c89ed09dc97bdcd8ebada034b31086c6076880de"},"exact_extension":{"frame":20,"root":[0,0,-0.25],"legs":[{"target":[2,0,-0.25],"pole":[2.1,6,5.75],"joints":[[2,0,11.75],[2.0000002777415182,0.00006666435221622172,5.750000000370351],[2,0.00009999999999742799,-0.249999999537037]],"sole":[1.9999999999999745,0.00009999999846392901,-0.249999999537037],"endpoint_error":0.00009999999999849967,"sole_endpoint_error":1.5337115665162256e-12},{"target":[-2,0,-0.25],"pole":null,"joints":[[-2,0,11.75],[-2,0.00006666666658744906,5.75000000037037],[-2,0.00009999999999742799,-0.249999999537037]],"sole":[-2,0.00009999999846371603,-0.249999999537037],"endpoint_error":0.00009999999999849967,"sole_endpoint_error":1.5337119595171256e-12}],"rgb_sha256":"a5c437da299e28e6a9ad55a89a7562b2cef13b7ca85870eb1f9f569b6040d11f"},"partial_blend":{"frame":25,"root":[0,0,-0.25],"legs":[{"target":[2,0,0],"pole":[2.1,6,5.75],"joints":[[2,0,11.75],[2.0000009891679085,0.00010925107749561972,5.750000000994732],[2,0.00009980299319187441,-0.2499999989977475]],"sole":[2.0000009891672907,0.00015915253702815434,-0.24999999879775547],"endpoint_error":0.2500000189190217,"sole_endpoint_error":0.00005935778639356076},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,11.75],[-2,0.00010925932005771189,5.750000000994801],[-2,0.00009980299319187441,-0.2499999989977475]],"sole":[-2,0.00015916081325211427,-0.24999999879768708],"endpoint_error":0.2500000189190217,"sole_endpoint_error":0.000059357820060577}],"rgb_sha256":"a5c437da299e28e6a9ad55a89a7562b2cef13b7ca85870eb1f9f569b6040d11f"},"zero_blend":{"frame":30,"root":[0,0,-0.25],"legs":[{"target":[2,0,0],"pole":[2.1,6,5.75],"joints":[[2,0,11.75],[2.0000002777415182,0.00006666435221622172,5.750000000370351],[2,0.00009999999999742799,-0.249999999537037]],"sole":[2.0000005554830365,0.00013332870443244344,-0.24999999925929828],"endpoint_error":0.2500000195370362,"sole_endpoint_error":0.0000333333331786299},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,11.75],[-2,0.00006666666658744906,5.75000000037037],[-2,0.00009999999999742799,-0.249999999537037]],"sole":[-2,0.00013333333317489812,-0.2499999992592592],"endpoint_error":0.2500000195370362,"sole_endpoint_error":0.00003333333317862753}],"rgb_sha256":"5d69779e59fd987360df5b7140be879a53566537539f7d05db1556f38116d075"},"collinear_pole":{"frame":35,"root":[0,0,-0.25],"legs":[{"target":[2,0,0],"pole":[2,0,5.75],"joints":[[2,0,11.75],[2,0.0002636755514182596,5.750000005793733],[2,0.00009288367191875196,-0.24999999177544474]],"sole":[2,0.00009288365175810651,-0.24999999177544563],"endpoint_error":0.25000000903019776,"sole_endpoint_error":2.0160645470814085e-11},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,11.75],[-2,0.0002636755514182596,5.750000005793733],[-2,0.00009288367191875196,-0.24999999177544474]],"sole":[-2,0.00009288365175810651,-0.24999999177544563],"endpoint_error":0.25000000903019776,"sole_endpoint_error":2.0160645470814085e-11}],"rgb_sha256":"dea42faf3742fcf3bc4841c2c38355daaa03455265923f5d85c9212341314156"},"near_extension_yaw":{"frame":40,"root":[0,0,-0.25],"legs":[{"target":[0,-2,0],"pole":[0.1,4,5.75],"joints":[[1.2246467991473532e-16,-2,11.75],[-2.0044474524188597e-16,-2,5.75],[8.714988923560257e-18,-2,-0.25]],"sole":[-5.233541703985072e-16,-2,-0.25],"endpoint_error":0.25,"sole_endpoint_error":5.320691593220675e-16},{"target":[0,2,0],"pole":null,"joints":[[-1.2246467991473532e-16,2,11.75],[2.0044474524188597e-16,2,5.75],[-8.714988923560257e-18,2,-0.25]],"sole":[5.233541703985072e-16,2,-0.25],"endpoint_error":0.25,"sole_endpoint_error":5.320691593220675e-16}],"rgb_sha256":"0c1c1ac8a4f15fd29f3dfae7cfc0f88f26aa1fe1bc27b3c3b6f72e33277e5096"},"near_extension_angle":{"frame":45,"root":[0,0,-0.25],"legs":[{"target":[2,0,0],"pole":[2.1,6,5.75],"joints":[[2,0,11.75],[2.0002172035499335,0.000042821748773236653,5.750000004084257],[2,0.00009288367191875196,-0.24999999177544474]],"sole":[1.9999999999798423,0.00009288367225471867,-0.24999999177544563],"endpoint_error":0.25000000903019776,"sole_endpoint_error":2.016045292063045e-11},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,11.75],[-2,0.0002636755514182596,5.750000005793733],[-2,0.00009288367191875196,-0.24999999177544474]],"sole":[-2,0.00009288365175810651,-0.24999999177544563],"endpoint_error":0.25000000903019776,"sole_endpoint_error":2.0160645470814085e-11}],"rgb_sha256":"70daadbecfe64deda1ac560e764205b90e93559b14f3545a28ce72148191be40"},"converged_angle":{"frame":50,"root":[0,0,-2],"legs":[{"target":[2,0,0],"pole":[2.1,6,6],"joints":[[2,0,10],[5.316164237451196,-0.05521977242308755,4.999999447301705],[2,0.00009999999923682168,-1.1510792319313623e-12]],"sole":[2.0000000000000018,0.00009999999923680086,-1.1519674103510624e-12],"endpoint_error":0.00009999999923682168,"sole_endpoint_error":1.9861364153407353e-15},{"target":[-2,0,0],"pole":null,"joints":[[-2,0,10],[-2,3.3166747898114295,5.00003316624707],[-2,0.00009999999923682168,-1.1510792319313623e-12]],"sole":[-2,0.00009999999923682168,-1.1510792319313623e-12],"endpoint_error":0.00009999999923682168,"sole_endpoint_error":0}],"rgb_sha256":"cce3070b6c0a645e48958f8ee2778b598d6d902e1b50d14941758d05b569fac4"}}""")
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
        if not (name in improved and i==0):
            assert n["info"]["ik_solved_joints_world"]==prev["joints"] and row["soles"][i]==prev["sole"],(name,i,n,prev,row["soles"][i])
            assert n["endpoint_error"]==prev["endpoint_error"] and n["sole_endpoint_error"]==prev["sole_endpoint_error"],(name,i,n,prev)


for name,row in by_name.items():
    if name in legacy:
        compare_legacy(name,row)
for name in improved:
    row=by_name[name]
    n=row["native"][0]
    prev=legacy[name]["legs"][0]
    assert 11.7<n["hip_target_distance"]<12 and prev["endpoint_error"]>.2 and n["endpoint_error"]<1e-8,(name,n,prev)
    p0,p1,p2=n["info"]["ik_solved_joints_world"]
    axis=unit(sub(p2,p0))
    knee=unit(radial(sub(p1,p0),axis))
    pole_direction=unit(radial(sub(n["pole"],p0),axis))
    angle=math.radians(n["info"]["ik_angle_offset"])
    expected=add([v*math.cos(angle) for v in pole_direction],[v*math.sin(angle) for v in cross(axis,pole_direction)])
    assert dot(knee,expected)>.999,(name,knee,expected,n)
    assert math.dist(p1,prev["joints"][1])>.5,(name,p1,prev)
for name in ("converged_deeper","converged_angle"):
    assert by_name[name]["native"][0]["endpoint_error"]<.005,(name,by_name[name])
for n in by_name["unreachable"]["native"]:
    assert n["hip_target_distance"]>12 and abs(n["endpoint_error"]-(n["hip_target_distance"]-12))<1e-5,n
for n in by_name["exact_extension"]["native"]:
    assert abs(n["hip_target_distance"]-12)<1e-5 and n["endpoint_error"]<.005,n
for n in by_name["nonuniform_guard"]["native"]:
    assert 11.7<n["hip_target_distance"]<12 and .2<n["endpoint_error"]<.3,n

frames=[c["frame"] for c in cases]
images,framing=take_frames(camera,frames,"solver",eye,feet)
for c in cases:
    row=by_name[c["name"]]
    if c["name"] in legacy:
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
        "note":"actual baseline artifact coordinates/RGB pinned for legacy controls, full-blend reachable explicit-pole correction verified; no-pole and nonuniform remain legacy",
        "legacy_baseline":legacy}
(root/"solver-convergence-product.json").write_text(json.dumps(report,indent=2)+"\n")
print("native two-link IK near-extension converges with exact legacy controls and reopen",flush=True)
