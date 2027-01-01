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

parser=argparse.ArgumentParser(description="native spotlight shadow receiver precision baseline")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
width,height=256,256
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


def decode(data,opaque=True):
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
            if opaque:
                assert all(x==255 for x in row[3::4]), ("nonopaque beauty",y)
            for x in range(0,stride,4):
                rgb.extend(row[x:x+3])
        else:
            rgb.extend(row)
        prev=row
    assert len(rgb)==width*height*3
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


def render(camera,label,renderer,pass_name="combined",samples=None):
    before=state()
    args={"camera_save_id":camera,"frame":0,"renderer":renderer,"width":width,"height":height,
          "render_pass":pass_name}
    if renderer=="realistic":
        args["samples"]=samples
    result=call("render_camera_frame",raw=True,**args)
    meta=json.loads(result["content"][0]["text"])
    assert meta["camera_save_id"]==camera and meta["frame"]==0 and (meta["width"],meta["height"])==(width,height),meta
    assert meta.get("render_pass","combined")==pass_name and meta["samples"]==(samples if renderer=="realistic" else 1),meta
    data=base64.b64decode(result["content"][1]["data"],validate=True)
    assert len(data)==meta["bytes"],meta
    (root/(label+".png")).write_bytes(data)
    pixels=decode(data,opaque=pass_name in ("combined","shadows"))
    assert state()==before,("native render mutated source/editor",label)
    return pixels


def capture(camera,label,renderer,pass_name="combined",samples=None):
    first=render(camera,label,renderer,pass_name,samples)
    repeat=render(camera,label+"-repeat",renderer,pass_name,samples)
    assert first==repeat,("same native render changed",label)
    return first


def wait(job):
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        status=call("get_export_status",job_id=job)
        if status["state"] not in ("starting","running"):
            return status
        time.sleep(.1)
    raise AssertionError(("export timeout",job))




assert call("get_app_state")["assets_ready"]
specs=(("standard","standard",None),("realistic1","realistic",1),("realistic4","realistic",4))
reports={}
failures=[]


def save_file():
    assert check_authored_precision()>0
    assert call("project_action",action="save")["saved"]
    path=Path(call("get_app_state")["project_file"])
    return path,path.read_bytes()


def create_scene(label,kind="spot_light",shape="cube",tilt=0):
    call("project_action",action="new",name=label,folder=str(root/label))
    call("set_playback",tempo=24,marker=0,playing=False)
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#101010",
         sky_color="#172536",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,brightness=1)
    if shape=="cube":
        receiver=block("flat cube receiver",(0,0,0),(10,.25,10),"#808080")
        if tilt:
            key(receiver,0,{"ROT_Z":tilt})
    else:
        receiver=create("surface","single face receiver",{"POS_Y":-2,"ROT_Z":180+tilt,
            "SCA_X":10,"SCA_Z":10,"RGB_MUL":"#808080","ROUGHNESS":.72})
        pivot=call("set_rotation_pivot",save_id=receiver,position=[0,0,0],enabled=True)
        assert pivot["enabled"] and pivot["effective_position"]==[0,0,0],pivot
    camera=create("camera","perpendicular camera",{"CAM_FOV":60})
    aim(camera,0,[0,-180,0],[0,0,0])
    values={"POS_X":0,"POS_Y":-80,"POS_Z":0,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"LIGHT_RANGE":200,
            "LIGHT_STRENGTH":3,"LIGHT_COLOR":"#FFFFFF","LIGHT_SIZE":0,"LIGHT_VOLUME_STRENGTH":0}
    if kind=="spot_light":
        values.update({"LIGHT_SPOT_RADIUS":60,"LIGHT_SPOT_SHARPNESS":.75})
    else:
        values.update({"LIGHT_AREA_SIZE_X":80,"LIGHT_AREA_SIZE_Z":80})
    light=create(kind,"untextured projector",values)
    if kind=="area_light":
        call("set_area_light_shape",save_id=light,shape="rectangle")
    normal_axis=controller("receiver native local face normal",[0,-1 if shape=="cube" else 1,0],receiver)
    beam_axis=controller("native nominal beam axis",[0,10,0],light)
    true_axis=controller("native projected beam sample",[.001,10,0],light)
    call("select_timelines",save_ids=[receiver])
    pose(0)
    orig=world(receiver)
    normal=unit(sub(world(normal_axis),orig))
    assert dot(normal,[0,-1,0])>.95,(label,orig,normal)
    beam=world(beam_axis)
    assert math.dist(beam,[0,-70,0])<1e-5 and math.dist(world(true_axis),[.001,-70,0])<1e-5,(label,beam,world(true_axis))
    assert call("configure_light_gobo",save_id=light,frame=0)["texture_save_id"] is None
    return receiver,light,camera,normal


def light_shadows(light,enabled):
    call("set_light_shadows",targets=[{"save_id":light,"shadows":enabled}])
    assert call("get_timeline",save_id=light)["casts_shadows"]==enabled


def picture(camera,label,passes=("combined","shadows","depth","normal"),selected=specs):
    return {name:{p:capture(camera,label+"-"+name+"-"+p,renderer,p,samples) for p in passes}
            for name,renderer,samples in selected}


def assert_geometry(a,b,label):
    for name in a:
        for p in ("depth","normal"):
            assert a[name][p]==b[name][p],("camera geometry pass changed",label,name,p)


def luminance_stats(image,off):
    energy=0
    cx=cy=0
    points=[]
    quadrants=[0,0,0,0]
    for y in range(height):
        for x in range(width):
            i=(y*width+x)*3
            e=max(0,sum(image[i:i+3])-sum(off[i:i+3]))
            if e:
                energy+=e
                cx+=(x+.5)*e
                cy+=(y+.5)*e
                points.append((x,y))
                quadrants[(2 if y>=height//2 else 0)+(1 if x>=width//2 else 0)]+=e
    assert energy>0 and len(points)>128,(energy,len(points))
    return {"energy":energy,"pixels":len(points),"centroid":[cx/energy-width/2,cy/energy-height/2],
            "quadrants":quadrants,"bbox":[min(x for x,y in points),min(y for x,y in points),
                                         max(x for x,y in points),max(y for x,y in points)]}


def compare(shadowless,shadowed,off):
    results={}
    for name in shadowless:
        a=shadowless[name]["combined"]
        b=shadowed[name]["combined"]
        off_rgb=off[name]["combined"]
        sa=luminance_stats(a,off_rgb)
        sb=luminance_stats(b,off_rgb)
        losses=[max(0,sum(a[i:i+3])-sum(b[i:i+3])) for i in range(0,len(a),3)]
        rows=[sum(losses[y*width:(y+1)*width]) for y in range(height)]
        columns=[sum(losses[x::width]) for x in range(width)]
        results[name]={"shadowless":sa,"shadowed":sb,"changed_rgb":changed(a,b),"lost_energy":sum(losses),
                       "lost_fraction":sum(losses)/sa["energy"],"loss_rows":rows,"loss_columns":columns,
                       "shadow_pass_changed":changed(shadowless[name]["shadows"],shadowed[name]["shadows"]),
                       "shadowless_sha256":digest(a),"shadowed_sha256":digest(b)}
    return results


def document_variant(source_path,source,changes,label):
    doc=json.loads(source)
    expected=json.loads(source)
    for sid,cast in changes.items():
        row=next(t for t in doc["timelines"] if t["id"]==sid)
        assert row.get("shadows") is (not cast),(sid,row)
        row["shadows"]=cast
    variant=source_path.with_name(label+".miproject")
    assert not variant.exists()
    variant.write_text(json.dumps(doc,ensure_ascii=False),encoding="utf-8")
    for sid,cast in changes.items():
        row=next(t for t in expected["timelines"] if t["id"]==sid)
        row["shadows"]=cast
    assert doc==expected and source_path.read_bytes()==source
    assert call("project_action",action="open",path=str(variant))["loaded"]
    actual_path,actual=save_file()
    assert actual_path.resolve()==variant.resolve(),(actual_path,variant)
    loaded=json.loads(actual)
    for sid,cast in changes.items():
        assert next(t for t in loaded["timelines"] if t["id"]==sid)["shadows"] is cast,(sid,cast,loaded)
    assert source_path.read_bytes()==source
    return variant,actual


def case(label,kind="spot_light",shape="cube",tilt=0):
    receiver,light,camera,normal=create_scene(label,kind,shape,tilt)
    light_shadows(light,False)
    call("set_timeline_flags",save_id=light,hide=True)
    pose(0)
    save_file()
    off=picture(camera,label+"-off",("combined",))
    call("set_timeline_flags",save_id=receiver,hide=True)
    pose(0)
    empty=picture(camera,label+"-empty",("combined",))
    center=((height//2)*width+width//2)*3
    assert all(changed(off[name]["combined"],empty[name]["combined"])>128 and
               off[name]["combined"][center:center+3]!=empty[name]["combined"][center:center+3] for name in off),(label,"receiver not visible")
    call("set_timeline_flags",save_id=receiver,hide=False)
    pose(0)
    assert picture(camera,label+"-receiver-restored",("combined",))==off
    call("set_timeline_flags",save_id=light,hide=False)
    pose(0)
    save_file()
    shadowless=picture(camera,label+"-shadowless")
    light_shadows(light,True)
    pose(0)
    path,source=save_file()
    shadowed=picture(camera,label+"-shadowed")
    assert_geometry(shadowless,shadowed,label)
    result=compare(shadowless,shadowed,off)
    print("native shadow receiver A/B "+json.dumps({"case":label,"normal":normal,
          "metrics":{n:{k:v for k,v in m.items() if k not in ("loss_rows","loss_columns")} for n,m in result.items()}}),flush=True)
    if kind=="spot_light" and shadowed!=shadowless:
        failures.append({"case":label,"reason":"self-shadow remains","metrics":{name:{"lost_fraction":m["lost_fraction"],"changed_rgb":m["changed_rgb"],"shadow_pass_changed":m["shadow_pass_changed"]} for name,m in result.items()}})
    if kind=="area_light":
        assert shadowless==shadowed,(label,result)
    assert path.read_bytes()==source
    variant,variant_bytes=document_variant(path,source,{receiver:False},label+"-receiver-noncasting")
    assert call("get_timeline",save_id=light)["casts_shadows"]
    pose(0)
    recovered=picture(camera,label+"-receiver-noncasting")
    assert recovered==shadowless,("receiver-only native shadow-cast change did not recover shadowless pixels",label,result)
    assert_geometry(recovered,shadowed,label)
    assert path.read_bytes()==source and variant.read_bytes()==variant_bytes
    details={"kind":kind,"shape":shape,"tilt":tilt,"normal":normal,"metrics":result,"receiver_noncasting_exact_shadowless":True,
             "camera_geometry_exact":True,"source_sha256":digest(source),"receiver_noncasting_sha256":digest(variant_bytes)}
    if label=="cube-perpendicular":
        blocker=block("foreground cast shadow blocker",(12,-38,0),(.4,.4,.4),"#808080")
        pose(0)
        path2,source2=save_file()
        blocking=picture(camera,label+"-blocker-shadowed")
        light_shadows(light,False)
        pose(0)
        blocker_clear=picture(camera,label+"-blocker-shadowless")
        assert_geometry(blocking,blocker_clear,label+"-blocker")
        for name in blocking:
            assert changed(blocking[name]["combined"],blocker_clear[name]["combined"])>128
            assert changed(blocking[name]["shadows"],blocker_clear[name]["shadows"])>128
        light_shadows(light,True)
        pose(0)
        assert picture(camera,label+"-blocker-shadow-restored")==blocking
        path2,source2=save_file()
        no_blocker_cast,bc_bytes=document_variant(path2,source2,{blocker:False},label+"-blocker-noncasting")
        assert call("get_timeline",save_id=light)["casts_shadows"]
        pose(0)
        noncasting_blocker=picture(camera,label+"-blocker-noncasting")
        assert noncasting_blocker==blocker_clear,("visible noncasting blocker did not preserve actual shadowless render",label)
        assert no_blocker_cast.read_bytes()==bc_bytes and path2.read_bytes()==source2
        details["blocker"]={name:{"beauty_changed":changed(blocking[name]["combined"],blocker_clear[name]["combined"]),
                                  "shadow_pass_changed":changed(blocking[name]["shadows"],blocker_clear[name]["shadows"])} for name in blocking}
        rows=[]
        for seq in ((shadowed,shadowless,recovered),(blocking,blocker_clear,noncasting_blocker)):
            for y in range(height):
                rows.append(b"".join(p["standard"]["combined"][y*width*3:(y+1)*width*3] for p in seq))
        write_png(root/"shadow-receiver-causal-sheet.png",width*3,height*2,rows)
    reports[label]=details


case("cube-perpendicular")
case("surface-perpendicular",shape="surface")
case("surface-tilted-left",shape="surface",tilt=-10)
case("surface-tilted-right",shape="surface",tilt=10)
case("area-perpendicular",kind="area_light")

def close_blocker_cases():
    receiver,light,camera,normal=create_scene("close-contact",shape="surface")
    aim(camera,0,[-70,-180,30],[0,0,0])
    light_shadows(light,True)
    pose(0)
    path,source=save_file()
    variant,variant_bytes=document_variant(path,source,{receiver:False},"close-contact-receiver-noncasting")
    blocker=block("thin blocker",(20,-2.4,0),(.4,.05,.4),"#808080")
    selected=(specs[0],specs[2])
    result={}
    for gap in (0,.01,.1,1,4):
        key(blocker,0,{"POS_Y":-2.4-gap})
        pose(0)
        assert abs(world(blocker)[1]+2.4+gap)<1e-5
        label="close-contact-gap-"+str(gap)
        light_shadows(light,True)
        pose(0)
        native_path,native_bytes=save_file()
        shadowed=picture(camera,label+"-shadowed",selected=selected)
        light_shadows(light,False)
        pose(0)
        clear=picture(camera,label+"-shadowless",selected=selected)
        assert_geometry(shadowed,clear,label)
        light_shadows(light,True)
        pose(0)
        restored=picture(camera,label+"-shadow-restored",selected=selected)
        assert restored==shadowed
        native_path,native_bytes=save_file()
        test_path,test_bytes=document_variant(native_path,native_bytes,{blocker:False},label+"-noncasting")
        pose(0)
        noncasting=picture(camera,label+"-noncasting",selected=selected)
        assert noncasting==clear,("visible noncasting close blocker changed native image",label)
        assert native_path.read_bytes()==native_bytes and test_path.read_bytes()==test_bytes
        result[str(gap)]={name:{"beauty_changed":changed(shadowed[name]["combined"],clear[name]["combined"]),
                                  "shadow_pass_changed":changed(shadowed[name]["shadows"],clear[name]["shadows"])} for name in shadowed}
        if any(m["beauty_changed"]<=8 or m["shadow_pass_changed"]<=8 for m in result[str(gap)].values()):
            failures.append({"case":label,"reason":"no independently visible close blocker shadow", "metrics":result[str(gap)]})
        print("native close blocker "+json.dumps({"gap":gap,"metrics":result[str(gap)]}),flush=True)
        call("project_action",action="open",path=str(native_path))
        pose(0)
        assert world(blocker)[1]==persisted_number(-2.4-gap)
    assert path.read_bytes()==source and variant.read_bytes()==variant_bytes
    return result


reports["close-contact"]=close_blocker_cases()

receiver,light,camera,normal=create_scene("settings-controls")
pose(0)
initial=call("get_render_capabilities")
configuration=[]
for preset in ("performance.mirender","extreme.mirender"):
    candidate=call("get_render_capabilities",preset=preset)["candidate_preset"]["standard"]
    assert candidate["supports_renderer"] and candidate["stored_settings"]["shadows"],candidate
    call("set_render_settings",preset=preset,renderer="standard")
    actual=call("get_render_capabilities")["selected_presets"]["standard"]
    assert actual["preset"]==preset and actual["stored_settings"]==candidate["stored_settings"],actual
    for size,light_range in ((0,150),(0,200),(0,400),(2,200)):
        key(light,0,{"LIGHT_SIZE":size,"LIGHT_RANGE":light_range})
        call("set_timeline_flags",save_id=light,hide=True)
        pose(0)
        save_file()
        label=f"settings-{preset.split('.')[0]}-size{size}-range{light_range}"
        selected=(specs[0],)
        off=picture(camera,label+"-off",("combined",),selected)
        call("set_timeline_flags",save_id=light,hide=False)
        light_shadows(light,False)
        pose(0)
        shadowless=picture(camera,label+"-shadowless",selected=selected)
        light_shadows(light,True)
        pose(0)
        save_file()
        shadowed=picture(camera,label+"-shadowed",selected=selected)
        assert_geometry(shadowless,shadowed,label)
        result=compare(shadowless,shadowed,off)
        configuration.append({"preset":preset,"actual_settings":actual["stored_settings"],"light_size":size,"light_range":light_range,"metrics":result})
        if shadowed!=shadowless:
            failures.append({"case":label,"reason":"self-shadow remains","changed_rgb":result["standard"]["changed_rgb"],"lost_fraction":result["standard"]["lost_fraction"]})
        print("native spotlight settings shadow "+json.dumps({"preset":preset,"size":size,"range":light_range,
            "lost_fraction":result["standard"]["lost_fraction"],"changed":result["standard"]["changed_rgb"]}),flush=True)
assert configuration[0]["actual_settings"]["shadows_spot_buffer_size"]!=configuration[-1]["actual_settings"]["shadows_spot_buffer_size"]
(root/"shadow-receiver-review.json").write_text(json.dumps({"method":"actual native receiver-only cast flag in disposable copy; camera depth/normal are geometry controls, shadows pass is accumulated light not raw shadow map",
    "cases":reports,"settings_controls":configuration,"initial_presets":initial["selected_presets"]},indent=2)+"\n")
print("native spotlight projection candidate failures "+json.dumps(failures),flush=True)
assert not failures,failures
print("native spotlight self-shadow receiver-only isolation, actual foreground shadow and settings controls verified",flush=True)
