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

parser=argparse.ArgumentParser(description="native gobo roll projection baseline")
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


def preview(camera,f,label,mode="realistic",pass_name="combined"):
    before=state()
    args={"camera_save_id":camera,"frame":f,"renderer":mode,"width":width,"height":height,
          "tone_histogram":True,"scopes":True,"render_pass":pass_name}
    if mode=="realistic":
        args["samples"]=4
    result=call("render_camera_frame",raw=True,**args)
    meta=json.loads(result["content"][0]["text"])
    assert meta["camera_save_id"]==camera and meta["frame"]==f and (meta["width"],meta["height"])==(width,height),meta
    assert meta.get("render_pass","combined")==pass_name,meta
    data=base64.b64decode(result["content"][1]["data"],validate=True)
    assert len(data)==meta["bytes"] and meta["tone_histogram"]["opaque_pixels"]==width*height,meta
    (root/(label+".png")).write_bytes(data)
    pixels=decode(data)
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
angles=[0,90,180,270,360]
frames=[0,10,20,30,40]
modes=("standard","realistic")
legacy=json.loads("""{"spot":{"off":{"standard":"2c536413e40a29124de8c1d4f628a30cd279e7c4d7c2bb98b79755bc75c1ce80","realistic":"6554410c40efbf1c05db3d4e78b1b426b31bcdf8b0ceb82ba25ff777ed74fd5c"},"clear-shadowed":{"standard":"d6da94a2db348f18ccb42731c88374a6a1619b27b5224a2c63cbd0d3e1742b16","realistic":"2ccc6af0baa8881e993d35d650ef696d275856d7226bad5361ed4ce1a9bddf76"},"clear-000":{"standard":"4bcb750843b44672f12ea4af468cbc09d9a095967941c01457e43c0eff972b84","realistic":"874695e917da7f66d01b81a302fc137cd5fec1f5f7fb2436bc03d1abec6ebfe7"},"clear-090":{"standard":"3afeccce9c6f98283427ef6494995c4b3222f244fd6b7981d5118acf099ca752","realistic":"fc613db7ed422e56f026dd328bcada039b54547b1a1660ce18ab9e0309750231"},"clear-180":{"standard":"b8d59333c5827b0e724e235beb7fec797fc08ace38bbd3558657ea31f7e046d6","realistic":"e57061d9e1a55f198474295c134350de640ddce8cd4b61a2ca9898319b58b6e5"},"clear-270":{"standard":"7ab21108b928afb3241a6ac268f5e737e180b72688a6641aa89679ac304a72bc","realistic":"09f956b301e601c67cfa5c9d9c28eb5cffb02a569b38b5d3a87d29b65d4f9091"},"clear-360":{"standard":"4bcb750843b44672f12ea4af468cbc09d9a095967941c01457e43c0eff972b84","realistic":"874695e917da7f66d01b81a302fc137cd5fec1f5f7fb2436bc03d1abec6ebfe7"},"gobo-000":{"standard":"588fd2563cadb5936587ff54389f98be002164acb642a84cb4831b0abf08d6be","realistic":"b93387bd19d8efce47356cc452d8e32ab1884216e792f3f0d45d75a84672cb22"},"gobo-090":{"standard":"ea29cabcf7cbb24d86e23ef283b88a97f77551735450ad1281ce4298cdfc7305","realistic":"7e87ebaa2411f5d285c7e8f1f09c4391a71e2a520291cf6a6dee48c61eb5fa67"},"gobo-180":{"standard":"4f01a92ee4b402554e859d5cb429dcf215e70621b5c37c730d74fe152622d340","realistic":"91b7bda52f35554fdc4dfdc7b2936cdf763fcb50080eeb17c0465a6746a4bfeb"},"gobo-270":{"standard":"fd51b6cc4c664212affe9ce0446e55d8656d450e594d3eae51a12284da0f65a1","realistic":"7bdd993b580012b61805ffb0b36b3998c777d1ad59289a29146c313ef9568178"},"gobo-360":{"standard":"588fd2563cadb5936587ff54389f98be002164acb642a84cb4831b0abf08d6be","realistic":"b93387bd19d8efce47356cc452d8e32ab1884216e792f3f0d45d75a84672cb22"}},"area":{"off":{"standard":"2c536413e40a29124de8c1d4f628a30cd279e7c4d7c2bb98b79755bc75c1ce80","realistic":"6554410c40efbf1c05db3d4e78b1b426b31bcdf8b0ceb82ba25ff777ed74fd5c"},"clear-shadowed":{"standard":"6b3f3c6685670a63cea6745ba258da70eb7ae9c45c407e08a9dc5bff2810bae6","realistic":"f6a39f893f95434e938f66aa0177c55d7b69f352677d7a33376cfc08bcc14183"},"clear-000":{"standard":"6b3f3c6685670a63cea6745ba258da70eb7ae9c45c407e08a9dc5bff2810bae6","realistic":"f6a39f893f95434e938f66aa0177c55d7b69f352677d7a33376cfc08bcc14183"},"clear-090":{"standard":"fbf610908388f5bc66aec591744495588fa5b3aa9653c6d3ecab2cfd18d02ab1","realistic":"d0f6bcf2b68e60da2844df1ce6bc9d840c103d7a1368f26744880ae226adf6be"},"clear-180":{"standard":"f80b2c53b885fbbab07b4b4f8a659c0d8e4964467765a2215baa26bdb99d84f0","realistic":"c84cdcad54518151bb5d2e94cd6ec6ea78eb6c4b369eb93e8601b3556f0a3129"},"clear-270":{"standard":"0f0210f375f5c20afccb532da8aa1194ad618eab25b683d50f3d819392650fc6","realistic":"ae1bb04826682442246c9c0965e62f84f013d9f710a66971e486029c3f54cb89"},"clear-360":{"standard":"6b3f3c6685670a63cea6745ba258da70eb7ae9c45c407e08a9dc5bff2810bae6","realistic":"f6a39f893f95434e938f66aa0177c55d7b69f352677d7a33376cfc08bcc14183"},"gobo-000":{"standard":"c1034dd6f00a0baa975a89a742af48e45769ec29f3f96a2821dfdc0907fe48f4","realistic":"3f93435b77fd62c1334e0409e173f256ebdc629c045f0c1acaa6ea93fe340f1a"},"gobo-090":{"standard":"cc855d9b0ec3662bbd0e587ce86d9b7e10131f7d984815673ae6bdde0bf2e722","realistic":"646414653239fe7f273ae1305a1012a7f713cd0db1f30317fd4e319e28c9a2d0"},"gobo-180":{"standard":"517c7665c9735ac9f22e9d2ae7279141a4234c9a324b75bf04674d243e8df7c7","realistic":"8ceb995b9fe3d0a83a24b922452f863057a830d16f43521d32dd90a6f36a3309"},"gobo-270":{"standard":"8273ba2be732ca686eff7695e18d8bd0320fa215573473a90bb64f28ac55f674","realistic":"f4f27c9ba9acf0dfc4dd4801ee1d14f5d1fd4b7d05f2908e65978d7615a19d66"},"gobo-360":{"standard":"c1034dd6f00a0baa975a89a742af48e45769ec29f3f96a2821dfdc0907fe48f4","realistic":"3f93435b77fd62c1334e0409e173f256ebdc629c045f0c1acaa6ea93fe340f1a"}}}""")
roll_property="LIGHT_SPOT_GOBO_LOCAL_ROLL"


def mask_png(path):
    size=32
    rows=[]
    for y in range(size):
        rows.append(b"".join(bytes((255,255,255) if x<16 and y<16 else (0,0,0)) for x in range(size)))
    write_png(path,size,size,rows)


def metrics(pixels,off):
    assert len(pixels)==len(off)==width*height*3
    energy=[0,0,0,0]
    cx=cy=0
    points=[]
    for y in range(height):
        for x in range(width):
            i=(y*width+x)*3
            e=max(0,sum(pixels[i:i+3])-sum(off[i:i+3]))
            if e:
                energy[(2 if y>=height//2 else 0)+(1 if x>=width//2 else 0)]+=e
                cx+=(x+.5)*e
                cy+=(y+.5)*e
                points.append((x,y))
    total=sum(energy)
    assert total>0 and len(points)>128,(energy,total,len(points))
    center=[cx/total-width/2,cy/total-height/2]
    return {"quadrant_energy":energy,"total_energy":total,"centroid_offset":center,
            "dominant_quadrant":max(range(4),key=lambda i:energy[i]),
            "dominant_fraction":max(energy)/total,
            "bbox":[min(x for x,y in points),min(y for x,y in points),max(x for x,y in points),max(y for x,y in points)],
            "nonzero_pixels":len(points)}


def capture(camera,f,label,pass_name="combined"):
    output={}
    for mode in modes:
        pixels,_=preview(camera,f,label+"-"+mode,mode,pass_name)
        repeat,_=preview(camera,f,label+"-"+mode+"-repeat",mode,pass_name)
        assert pixels==repeat,("native repeat changed",label,mode)
        output[mode]=pixels
    return output


def pins(kind,name,images):
    assert {mode:digest(images[mode]) for mode in modes}==legacy[kind][name],(kind,name,{mode:digest(images[mode]) for mode in modes})


def save_file():
    count=check_authored_precision()
    assert count>0
    assert call("project_action",action="save")["saved"]
    project=Path(call("get_app_state")["project_file"])
    return project,project.read_bytes(),count


def scene(kind):
    label="spot" if kind=="spot_light" else "area"
    call("project_action",action="new",name=label+" gobo roll",folder=str(root/label))
    call("set_playback",tempo=24,marker=0,playing=False)
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#101010",
         sky_color="#172536",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,brightness=1)
    receiver=block("flat receiver",(0,0,0),(10,.25,10),"#808080")
    camera=create("camera","perpendicular receiver camera",{"CAM_FOV":60})
    aim(camera,0,[0,-180,0],[0,0,0])
    values={"POS_X":0,"POS_Y":-80,"POS_Z":0,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"LIGHT_RANGE":200,
            "LIGHT_STRENGTH":3,"LIGHT_COLOR":"#FFFFFF","LIGHT_SIZE":0,"LIGHT_VOLUME_STRENGTH":0}
    if kind=="spot_light":
        values.update({"LIGHT_SPOT_RADIUS":60,"LIGHT_SPOT_SHARPNESS":.75})
    else:
        values.update({"LIGHT_AREA_SIZE_X":80,"LIGHT_AREA_SIZE_Z":80})
    light=create(kind,"projector",values)
    if kind=="area_light":
        call("set_area_light_shape",save_id=light,shape="rectangle")
    axis=controller("native local beam axis",[0,10,0],light)
    projection_axis=controller("native projected beam sample",[.001,10,0],light)
    up=controller("native local up",[0,0,10],light)
    for f,angle in zip(frames,angles):
        key(light,f,{"ROT_Y":angle%360,"ROT_X":0,"ROT_Z":0})
    call("select_timelines",save_ids=[receiver])
    pose(0)
    world_orig=world(light)
    beam=world(axis)
    assert math.dist(world_orig,[0,-80,0])<1e-5 and math.dist(beam,[0,-70,0])<1e-5,(kind,world_orig,beam)
    vectors=[]
    actual_projection_axes=[]
    for f,angle in zip(frames,angles):
        pose(f)
        row=call("get_timeline",save_id=light)["values"]
        assert row.get("ROT_X",0)==0 and row.get("ROT_Z",0)==0 and row.get("ROT_Y",0)==angle%360,(kind,f,row)
        assert math.dist(world(light),world_orig)<1e-5 and math.dist(world(axis),beam)<1e-5,(kind,f,world(light),world(axis))
        vector=sub(world(up),world_orig)
        assert abs(math.sqrt(dot(vector,vector))-10)<1e-5 and abs(dot(vector,[0,1,0]))<1e-5,(f,vector)
        vectors.append(vector)
        actual_projection_axes.append(world(projection_axis))
        assert abs(math.dist(actual_projection_axes[-1],beam)-.001)<1e-5,(kind,f,actual_projection_axes[-1],beam)
    assert math.dist(actual_projection_axes[0],actual_projection_axes[4])<1e-5
    assert abs(math.dist(actual_projection_axes[0],actual_projection_axes[2])-.002)<1e-5,actual_projection_axes
    assert all(abs(dot(vectors[i],vectors[i+1]))<1e-4 for i in range(4)),vectors
    assert math.dist(vectors[0],vectors[4])<1e-5 and math.dist(vectors[0],[-v for v in vectors[2]])<1e-5,vectors
    source_texture=root/(label+"-quadrant-mask.png")
    mask_png(source_texture)
    resource=call("import_asset",path=str(source_texture),type="texture")
    assert resource["ready"],resource
    pose(0)
    call("set_timeline_flags",save_id=light,hide=True)
    save_file()
    off=capture(camera,0,label+"-off")
    pins(label,"off",off)
    call("set_timeline_flags",save_id=receiver,hide=True)
    pose(0)
    empty=capture(camera,0,label+"-off-receiver-hidden")
    center=((height//2)*width+width//2)*3
    receiver_visibility={mode:changed(off[mode],empty[mode]) for mode in modes}
    for mode in modes:
        assert receiver_visibility[mode]>128 and off[mode][center:center+3]!=empty[mode][center:center+3],(kind,mode,receiver_visibility)
    call("set_timeline_flags",save_id=receiver,hide=False)
    pose(0)
    assert capture(camera,0,label+"-off-receiver-restored")==off
    print("native gobo flat receiver actual visibility "+json.dumps({"kind":kind,"changed_pixels":receiver_visibility}),flush=True)
    pose(40)
    assert capture(camera,40,label+"-off-cycle")==off
    call("set_timeline_flags",save_id=light,hide=False)
    pose(0)
    save_file()
    assert call("get_timeline",save_id=light)["casts_shadows"]
    shadowed=capture(camera,0,label+"-clear-shadowed")
    pins(label,"clear-shadowed",shadowed)
    shadowed_metrics={mode:metrics(shadowed[mode],off[mode]) for mode in modes}
    print("native gobo shadowed clear receiver "+json.dumps({"kind":kind,"metrics":shadowed_metrics}),flush=True)
    edit=call("set_light_shadows",targets=[{"save_id":light,"shadows":False}])
    assert edit["changed"]==1 and not call("get_timeline",save_id=light)["casts_shadows"],edit
    save_file()
    clear={}
    clear_metrics={}
    for f,angle in zip(frames,angles):
        pose(f)
        read=call("configure_light_gobo",save_id=light,frame=f)
        assert read["texture_save_id"] is None,read
        clear[angle]=capture(camera,f,f"{label}-clear-{angle:03d}")
        pins(label,f"clear-{angle:03d}",clear[angle])
        clear_metrics[angle]={mode:metrics(clear[angle][mode],off[mode]) for mode in modes}
        for mode in modes:
            assert math.hypot(*clear_metrics[angle][mode]["centroid_offset"])<3,(kind,angle,mode,clear_metrics[angle])
    assert clear[360]==clear[0],("untextured return roll changed",kind,clear_metrics)
    clear_roll_differences={mode:[changed(clear[0][mode],clear[a][mode]) for a in angles] for mode in modes}
    shadow_differences={mode:changed(shadowed[mode],clear[0][mode]) for mode in modes}
    for mode in modes:
        assert all(math.dist(clear_metrics[a][mode]["centroid_offset"],clear_metrics[0][mode]["centroid_offset"])<1 for a in angles),clear_metrics
        if kind=="spot_light":
            assert math.hypot(*shadowed_metrics[mode]["centroid_offset"])>10 and shadow_differences[mode]>128,(kind,mode,shadowed_metrics,shadow_differences)
    print("native gobo isolated shadowless beam "+json.dumps({"kind":kind,"clear":clear_metrics,"shadow_differences":shadow_differences,"roll_differences":clear_roll_differences}),flush=True)
    for f in frames:
        pose(f)
        call("configure_light_gobo",save_id=light,frame=f,texture_save_id=resource["save_id"],offset=[0,0],repeat=[1,1])
        read=call("configure_light_gobo",save_id=light,frame=f)
        assert read["texture_save_id"]==resource["save_id"],read
    call("select_timelines",save_ids=[receiver])
    pose(0)
    project,source,numeric=save_file()
    assert roll_property.encode() not in source,("default false was serialized",kind)
    rendered={}
    report={}
    for f,angle in zip(frames,angles):
        pose(f)
        rendered[angle]=capture(camera,f,f"{label}-gobo-{angle:03d}")
        pins(label,f"gobo-{angle:03d}",rendered[angle])
        report[angle]={}
        for mode in modes:
            assert rendered[angle][mode]!=clear[angle][mode] and rendered[angle][mode]!=off[mode],(kind,mode,angle)
            m=metrics(rendered[angle][mode],off[mode])
            m["rgb_sha256"]=digest(rendered[angle][mode])
            m["clear_rgb_sha256"]=digest(clear[angle][mode])
            assert m["dominant_fraction"]>.65 and math.hypot(*m["centroid_offset"])>8,(kind,mode,angle,m)
            report[angle][mode]=m
    print("native gobo roll actual metrics "+json.dumps({"kind":kind,"axes":vectors,"clear":clear_metrics,"gobo":report}),flush=True)
    assert rendered[360]==rendered[0],("gobo return roll changed",kind,report)
    gobo_roll_differences={mode:[changed(rendered[0][mode],rendered[a][mode]) for a in angles] for mode in modes}
    if kind=="spot_light":
        for mode in modes:
            rows=[report[a][mode] for a in angles]
            assert all(row["dominant_quadrant"]==rows[0]["dominant_quadrant"] for row in rows),(kind,mode,rows)
            assert all(math.dist(row["centroid_offset"],rows[0]["centroid_offset"])<1 for row in rows),(kind,mode,rows)
            assert all(dot(unit(row["centroid_offset"]),unit(rows[0]["centroid_offset"]))>.999 for row in rows),(kind,mode,rows)
    else:
        for mode in modes:
            rows=[report[a][mode] for a in angles]
            assert len({row["dominant_quadrant"] for row in rows[:4]})==4,(kind,mode,rows)
            assert rows[0]["dominant_quadrant"]==rows[4]["dominant_quadrant"],(kind,mode,rows)
            directions=[unit(row["centroid_offset"]) for row in rows]
            assert all(abs(dot(directions[i],directions[i+1]))<.3 for i in range(4)),(kind,mode,rows)
            assert dot(directions[0],directions[2])<-.9,(kind,mode,rows)
    assert project.read_bytes()==source
    assert call("project_action",action="open",path=str(project))["loaded"]
    call("select_timelines",save_ids=[receiver])
    for f,angle in zip(frames,angles):
        pose(f)
        assert math.dist(world(axis),beam)<1e-5 and math.dist(sub(world(up),world_orig),vectors[angles.index(angle)])<1e-5
        assert math.dist(world(projection_axis),actual_projection_axes[angles.index(angle)])<1e-5
        assert not call("get_timeline",save_id=light)["casts_shadows"]
        actual=capture(camera,f,f"{label}-gobo-reopened-{angle:03d}")
        assert actual==rendered[angle],("reopened gobo changed",kind,angle)
        assert call("configure_light_gobo",save_id=light,frame=f)["texture_save_id"]==resource["save_id"]
    assert project.read_bytes()==source
    for mode in modes:
        rows=[]
        for y in range(height):
            rows.append(b"".join(rendered[a][mode][y*width*3:(y+1)*width*3] for a in angles[:4]))
        write_png(root/f"{label}-{mode}-roll-sheet.png",width*4,height,rows)
    final={"kind":kind,"light":light,"camera":camera,"receiver":receiver,"axis":axis,"up":up,"native_up_vectors":vectors,
            "world_origin":world_orig,"world_beam_axis_sample":beam,"native_projected_axis_samples":actual_projection_axes,"canonical_fields":numeric,
            "source_sha256":digest(source),"receiver_visibility":receiver_visibility,"clear":clear_metrics,"gobo":report,"texture":resource["save_id"],
            "shadowed_clear":shadowed_metrics,"shadow_differences":shadow_differences,"clear_roll_differences":clear_roll_differences,
            "gobo_roll_differences":gobo_roll_differences,"note":"projection roll isolated with native shadow casting disabled; shadowed original remains a separate observed control"}
    (root/(label+"-roll.json")).write_text(json.dumps(final,indent=2)+"\n")
    return final


def read_roll(light):
    return bool(call("get_timeline",save_id=light)["values"].get(roll_property,False))


def set_roll(light,f,enabled):
    key(light,f,{roll_property:enabled})
    pose(f)
    assert read_roll(light)==enabled,(light,f,enabled)


def local_roll(scene_info):
    light,camera,receiver=scene_info["light"],scene_info["camera"],scene_info["receiver"]
    texture=scene_info["texture"]
    pose(0)
    off={}
    for mode in modes:
        off[mode]=decode((root/f"spot-off-{mode}.png").read_bytes())
    for f in frames:
        pose(f)
        assert not read_roll(light)
    project=Path(call("get_app_state")["project_file"])
    source=project.read_bytes()
    assert roll_property.encode() not in source
    pose(10)
    before=call("get_timeline",save_id=light)
    set_roll(light,10,True)
    pose(5)
    assert not read_roll(light)
    pose(15)
    assert read_roll(light)
    pose(20)
    assert not read_roll(light)
    pose(10)
    changed_view=capture(camera,10,"spot-opt-in-undo-reference")
    assert all(digest(changed_view[m])!=legacy["spot"]["gobo-090"][m] for m in modes)
    call("history_action",action="undo")
    pose(10)
    assert not read_roll(light)
    undone=call("get_timeline",save_id=light)
    def authored_keys(row):
        return [{k:v for k,v in frame.items() if k not in ("id","selected")} for frame in row["keyframes"]]
    assert authored_keys(undone)==authored_keys(before),("local roll undo changed unrelated authored keys",before,undone)
    pins("spot","gobo-090",capture(camera,10,"spot-opt-in-undone"))
    call("history_action",action="redo")
    pose(10)
    assert read_roll(light) and capture(camera,10,"spot-opt-in-redone")==changed_view
    assert project.read_bytes()==source
    for f in frames:
        set_roll(light,f,True)
    call("select_timelines",save_ids=[receiver])
    pose(0)
    project,source,numeric=save_file()
    doc=json.loads(source)
    light_row=next(row for row in doc["timelines"] if row["id"]==light)
    assert all(light_row["keyframes"][str(f)][roll_property] is True for f in frames),light_row
    assert roll_property not in light_row["default_values"],light_row
    images={}
    review={}
    for f,angle in zip(frames,angles):
        pose(f)
        assert read_roll(light)
        images[angle]=capture(camera,f,f"spot-local-{angle:03d}")
        review[angle]={mode:metrics(images[angle][mode],off[mode])|{"rgb_sha256":digest(images[angle][mode])} for mode in modes}
        assert all(m["dominant_fraction"]>.65 and math.hypot(*m["centroid_offset"])>8 for m in review[angle].values()),review[angle]
    pins("spot","gobo-000",images[0])
    assert images[360]==images[0]
    for mode in modes:
        rows=[review[a][mode] for a in angles]
        assert [row["dominant_quadrant"] for row in rows]==[0,1,3,2,0],(mode,rows)
        ds=[unit(row["centroid_offset"]) for row in rows]
        assert all(abs(dot(ds[i],ds[i+1]))<.3 for i in range(4)) and dot(ds[0],ds[2])<-.9,(mode,rows)
        for angle in (90,180,270):
            assert digest(images[angle][mode])!=legacy["spot"][f"gobo-{angle:03d}"][mode],(mode,angle)
        write_png(root/f"spot-local-{mode}-sheet.png",width*4,height,
                  [b"".join(images[a][mode][y*width*3:(y+1)*width*3] for a in angles[:4]) for y in range(height)])
    assert project.read_bytes()==source
    assert call("project_action",action="open",path=str(project))["loaded"]
    call("select_timelines",save_ids=[receiver])
    for f,angle in zip(frames,angles):
        pose(f)
        assert read_roll(light) and call("configure_light_gobo",save_id=light,frame=f)["texture_save_id"]==texture
        assert capture(camera,f,f"spot-local-reopened-{angle:03d}")==images[angle]
    assert project.read_bytes()==source

    for f,angle in zip(frames,angles):
        pose(f)
        call("configure_light_gobo",save_id=light,frame=f,texture_save_id=None)
        assert read_roll(light)
        assert call("configure_light_gobo",save_id=light,frame=f)["texture_save_id"] is None
        pins("spot",f"clear-{angle:03d}",capture(camera,f,f"spot-local-no-gobo-{angle:03d}"))
    pose(0)
    save_file()
    white_path=root/"white-mask.png"
    write_png(white_path,32,32,[bytes((255,255,255))*32 for _ in range(32)])
    white=call("import_asset",path=str(white_path),type="texture")
    assert white["ready"]
    pose(10)
    call("configure_light_gobo",save_id=light,frame=10,texture_save_id=white["save_id"],offset=[0,0],repeat=[1,1])
    blocker=block("foreground shadow caster",(12,-38,0),(.4,.4,.4),"#808080")
    call("set_light_shadows",targets=[{"save_id":light,"shadows":True}])
    assert call("get_timeline",save_id=light)["casts_shadows"]
    set_roll(light,10,False)
    pose(10)
    save_file()
    before_shadow=capture(camera,10,"spot-white-legacy-shadow-pass","shadows")
    before_beauty=capture(camera,10,"spot-white-legacy-shadow-beauty")
    set_roll(light,10,True)
    pose(10)
    save_file()
    after_shadow=capture(camera,10,"spot-white-local-shadow-pass","shadows")
    after_beauty=capture(camera,10,"spot-white-local-shadow-beauty")
    assert before_shadow==after_shadow and before_beauty==after_beauty,("white cookie local roll changed shadow or beam",{
        mode:{"shadow":changed(before_shadow[mode],after_shadow[mode]),"beauty":changed(before_beauty[mode],after_beauty[mode])} for mode in modes})
    call("set_light_shadows",targets=[{"save_id":light,"shadows":False}])
    pose(10)
    shadowless=capture(camera,10,"spot-white-local-shadowless","shadows")
    assert all(changed(shadowless[m],after_shadow[m])>128 for m in modes)
    call("set_light_shadows",targets=[{"save_id":light,"shadows":True}])
    pose(10)
    assert capture(camera,10,"spot-white-local-shadow-restored","shadows")==after_shadow
    call("set_timeline_flags",save_id=blocker,hide=True)
    pose(10)
    without_blocker=capture(camera,10,"spot-white-local-blocker-hidden","shadows")
    assert all(changed(without_blocker[m],after_shadow[m])>128 for m in modes)
    call("set_timeline_flags",save_id=blocker,hide=False)
    pose(10)
    assert capture(camera,10,"spot-white-local-blocker-restored","shadows")==after_shadow
    save_file()
    report={"local_roll":review,"canonical_fields":numeric,"old_source_sha256":digest(source),
            "shadow_difference":{m:changed(shadowless[m],after_shadow[m]) for m in modes},
            "blocker_difference":{m:changed(without_blocker[m],after_shadow[m]) for m in modes},
            "white_cookie_shadow_exact":True}
    (root/"spot-local-roll.json").write_text(json.dumps(report,indent=2)+"\n")
    print("native local spotlight gobo opt-in rotates quarter mask, preserves white-cookie shadow and exact legacy controls "+json.dumps(report),flush=True)


spot=scene("spot_light")
local_roll(spot)
area=scene("area_light")
print("native spotlight local gobo roll opt-in preserves legacy projections, shadow controls, history and reopen",flush=True)
