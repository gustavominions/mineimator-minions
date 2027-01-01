import argparse
import base64
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
opts.output_directory.mkdir(parents=True,exist_ok=True)
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid=0

def call(name, /, *, image=False, **args):
    global rid
    rid+=1
    request=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(request,timeout=120) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    if image:
        data=base64.b64decode(result["content"][1]["data"],validate=True)
        return data
    return json.loads(result["content"][0]["text"])

def png_rgba(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    header = None
    compressed = bytearray()
    palette = b""
    transparency = b""
    while pos < len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        assert len(body) == length and zlib.crc32(kind + body) & 0xffffffff == struct.unpack_from(">I", data, pos + 8 + length)[0]
        pos += length + 12
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            compressed.extend(body)
        elif kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            transparency = body
        elif kind == b"IEND":
            break
    assert header is not None and pos == len(data)
    width, height, depth, color, compression, filtering, interlace = header
    assert (width, height) == (192, 128) and depth == 8 and (compression, filtering, interlace) == (0, 0, 0), header
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    previous = bytearray(stride)
    rgba = bytearray()
    for y in range(height):
        start = y * (stride + 1)
        mode = raw[start]
        assert 0 <= mode <= 4, mode
        row = bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if mode == 1:
                row[x] = (row[x] + a) & 255
            elif mode == 2:
                row[x] = (row[x] + b) & 255
            elif mode == 3:
                row[x] = (row[x] + ((a + b) // 2)) & 255
            elif mode == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[x] = (row[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        for x in range(0, stride, channels):
            value = row[x:x + channels]
            if color == 6:
                rgba.extend(value)
            elif color == 2:
                alpha = 0 if transparency and tuple(value) == struct.unpack(">HHH", transparency) else 255
                rgba.extend(value + bytes((alpha,)))
            elif color == 3:
                index = value[0]
                assert index * 3 + 3 <= len(palette)
                rgba.extend(palette[index * 3:index * 3 + 3])
                rgba.append(transparency[index] if index < len(transparency) else 255)
            elif color == 4:
                gray, alpha = value
                rgba.extend((gray, gray, gray, alpha))
            else:
                gray = value[0]
                alpha = 0 if transparency and gray == struct.unpack(">H", transparency)[0] else 255
                rgba.extend((gray, gray, gray, alpha))
        previous = row
    return bytes(rgba)


def read(sid):
    return call("get_timeline",save_id=sid)
def pos(sid):
    return read(sid)["world_pos"]
def dot(a,b):
    return sum(x*y for x,y in zip(a,b))
def norm(a):
    return math.sqrt(dot(a,a))
def near(a,b,tolerance=1e-5):
    assert len(a)==len(b) and all(abs(x-y)<tolerance for x,y in zip(a,b)),(a,b)
def basis(owner,markers):
    origin=pos(owner)
    return [[p-o for p,o in zip(pos(sid),origin)] for sid in markers]
def changed_pixels(a,b):
    return sum(a[i:i+4]!=b[i:i+4] for i in range(0,len(a),4))
def release(base):
    active=call("get_app_state")
    assert active["project_folder"] and Path(active["project_folder"]).resolve().is_relative_to(base),active
    folder=Path(tempfile.mkdtemp(prefix=".look-at-release-",dir=opts.output_directory.resolve())).resolve()
    assert not folder.is_relative_to(base)
    call("project_action",action="new",name="look-at-release",folder=str(folder))
    deadline=time.monotonic()+30
    idle=0
    while time.monotonic()<deadline:
        state=call("get_app_state")
        diagnostics=call("get_asset_diagnostics")
        if (state["assets_ready"] and not state["window_state"] and not state["placing"] and
            not state["timeline_playing"] and not state["project_changed"] and state["timeline_count"]==0 and
            not state["selected_save_ids"] and Path(state["project_folder"]).resolve()==folder and
            Path(state["project_file"]).resolve()==folder/"look-at-release.miproject" and not diagnostics["project_loading"]):
            idle+=1
            if idle==2:
                return
        else:
            idle=0
        time.sleep(.25)
    raise AssertionError(("native look-at fixture project not released",state,diagnostics))

assert call("get_app_state")["assets_ready"]
cases=[]
with tempfile.TemporaryDirectory(prefix="minions-look-at-coincident-") as tmp:
    base=Path(tmp).resolve()
    for label,parent_scale in (("uniform",1),("nonuniform",2)):
        folder=base/label
        call("project_action",action="new",name="look-at-"+label,folder=str(folder))
        parent=call("create_object",type="controller",name="shared parent",
            values={"SCA_X":parent_scale,"SCA_Y":1,"SCA_Z":1})["save_id"]
        initial={"POS_X":4,"POS_Y":5,"POS_Z":0}
        owner=call("create_object",type="controller",name="rotated owner",parent_save_id=parent,
            values=dict(initial,ROT_Z=45))["save_id"]
        target=call("create_object",type="controller",name="coincident independent target",parent_save_id=parent,
            values=initial)["save_id"]
        markers=[]
        for axis,color in zip(("X","Y","Z"),("#E06040","#4080E0","#70D060")):
            markers.append(call("create_object",type="cube",name=axis+" basis",parent_save_id=owner,
                values={"POS_"+axis:24,"SCA_X":.25,"SCA_Y":.25,"SCA_Z":.25,"RGB_MUL":color})["save_id"])
        camera=call("create_object",type="camera",name="basis camera",
            values={"POS_X":0,"POS_Y":-220,"POS_Z":10,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
        call("set_environment",ground_show=False,sky_clouds_show=False)
        call("set_playback",marker=0,playing=False)
        seed=Path(call("project_action",action="save")["path"])
        seed_bytes=seed.read_bytes()
        doc=json.loads(seed_bytes)
        next(row for row in doc["timelines"] if row["id"]==owner)["scale_resize"]=False
        project=folder/"no-resize.miproject"
        project.write_text(json.dumps(doc),encoding="utf-8")
        assert call("project_action",action="open",path=str(project))["loaded"]
        ids=[parent,owner,target,camera]+markers
        modes=("standard","realistic")

        def snapshot(name,frame=0):
            call("set_playback",marker=frame,playing=False)
            call("select_timelines",save_ids=[camera])
            state=call("get_app_state")
            rows={sid:read(sid) for sid in ids}
            source=project.read_bytes()
            points=basis(owner,markers)
            origin=pos(owner)
            target_pos=pos(target)
            pixels={}
            for mode in modes:
                args=dict(camera_save_id=camera,renderer=mode,frame=frame,width=192,height=128,samples=2)
                image=call("render_camera_frame",image=True,**args)
                pixels[mode]=png_rgba(image)
                assert png_rgba(call("render_camera_frame",image=True,**args))==pixels[mode]
                (opts.output_directory/(label+"-"+name+"-"+mode+".png")).write_bytes(image)
            assert call("get_app_state")==state and {sid:read(sid) for sid in ids}==rows
            assert project.read_bytes()==source and seed.read_bytes()==seed_bytes
            authored_value=next(k["values"]["ROT_Z"] for k in rows[owner]["keyframes"] if k["frame"]==0)
            live_value=rows[owner]["values"]["ROT_Z"]
            constrained=name.startswith("limit-")
            print("native look-at coincident sample",label,name,json.dumps({"origin":origin,"target":target_pos,"basis":points,
                "authored_rotation_z":authored_value,"evaluated_rotation_z":live_value},sort_keys=True),flush=True)
            assert authored_value==45 and live_value==(30 if constrained else 45),(name,authored_value,live_value,rows[owner])
            return origin,target_pos,points,pixels

        def equal_pose(a,b):
            return a[0]==b[0] and a[2]==b[2] and a[3]==b[3]
        def coincident(sample):
            assert sample[0]==sample[1],sample[:2]
        def direction(sample,sign=1):
            assert sample[0]!=sample[1]
            near([x/norm(sample[2][1]) for x in sample[2][1]],[sign,0,0])
            near([x/norm(sample[2][0]) for x in sample[2][0]],[0,-sign,0])
        def positive(a,b):
            return {mode:changed_pixels(a[3][mode],b[3][mode]) for mode in modes}
        def edit(amount,frame=0,**kwargs):
            row=call("configure_look_at",save_id=owner,frame=frame,blend=amount,**kwargs)
            assert row["modifier_save_id"]==modifier and row["blend"]==amount and row["target_save_id"]==target,row

        before=snapshot("before")
        coincident(before)
        assert abs(before[2][1][0])>10 and abs(before[2][1][1])>10
        if label=="nonuniform":
            assert abs(dot(before[2][0],before[2][1]))>100
        else:
            assert abs(dot(before[2][0],before[2][1]))<1e-5
        row=call("configure_look_at",save_id=owner,target_save_id=target,angular_offset=[0,0,0],blend=0,frame=0)
        modifier=row["modifier_save_id"]
        assert modifier and row["target_save_id"]==target
        ids.append(modifier)
        zero=snapshot("zero")
        coincident(zero)
        assert equal_pose(zero,before)
        edit(.5)
        half=snapshot("half")
        coincident(half)
        edit(1)
        full=snapshot("full")
        coincident(full)
        coincident_exact=[equal_pose(half,zero),equal_pose(full,zero)]
        print("native look-at coincident result",label,json.dumps({"exact":coincident_exact,
            "half_pixels":positive(half,zero),"full_pixels":positive(full,zero)}),flush=True)

        assert call("history_action",action="undo")["ok"]
        assert call("configure_look_at",save_id=owner)["blend"]==.5
        undone=snapshot("undo")
        assert equal_pose(undone,half)
        assert call("history_action",action="redo")["ok"]
        assert call("configure_look_at",save_id=owner)["blend"]==1
        redone=snapshot("redo")
        assert equal_pose(redone,full)
        saved=call("project_action",action="save")
        assert saved["saved"]
        project=Path(saved["path"])
        authored=json.loads(project.read_bytes())
        key=next(row for row in authored["timelines"] if row["id"]==modifier)["keyframes"]["0"]
        assert key["LOOK_AT_TARGET"]==target and key.get("LOOK_AT_BLEND",1)==1
        assert next(row for row in authored["timelines"] if row["id"]==owner)["scale_resize"] is False
        assert call("project_action",action="open",path=str(project))["loaded"]
        reopened=snapshot("reopened")
        coincident(reopened)
        assert equal_pose(reopened,full)
        print("native look-at coincident history and authored reopen exact "+label,flush=True)

        edit(1,angular_offset=[0,0,90])
        assert call("configure_look_at",save_id=owner)["angular_offset"]==[0,0,90]
        undefined_offset=snapshot("coincident-offset")
        coincident(undefined_offset)
        offset_exact=equal_pose(undefined_offset,zero)
        print("native look-at coincident angular offset result",label,json.dumps({"exact":offset_exact,
            "pixels":positive(undefined_offset,zero)}),flush=True)
        assert call("history_action",action="undo")["ok"]
        assert call("configure_look_at",save_id=owner)["angular_offset"]==[0,0,0]
        assert equal_pose(snapshot("coincident-offset-undo"),reopened)
        assert call("history_action",action="redo")["ok"]
        assert call("configure_look_at",save_id=owner)["angular_offset"]==[0,0,90]
        assert equal_pose(snapshot("coincident-offset-redo"),undefined_offset)
        edit(1,angular_offset=[0,0,0])

        call("set_timeline_values",save_id=target,frame=0,values={"POS_X":24})
        distinct=snapshot("distinct")
        assert distinct[1][0]>distinct[0][0] and distinct[1][1:]==distinct[0][1:]
        direction(distinct)
        assert all(value>0 for value in positive(distinct,zero).values())
        edit(1,angular_offset=[0,0,90])
        offset=snapshot("offset")
        near([x/norm(offset[2][0]) for x in offset[2][0]],[-1,0,0])
        near([x/norm(offset[2][1]) for x in offset[2][1]],[0,-1,0])
        assert all(value>0 for value in positive(offset,distinct).values())
        edit(1,angular_offset=[0,0,0])
        call("set_timeline_values",save_id=target,frame=0,values={"POS_X":4+1/1024})
        close=snapshot("near-distinct")
        assert 0<close[1][0]-close[0][0]<.01 and close[1][1:]==close[0][1:]
        direction(close)
        assert equal_pose(close,distinct)
        print("native look-at distinct near and angular-offset controls exact "+label,flush=True)

        call("set_timeline_values",save_id=target,frame=0,values={"POS_X":-16,"TRANSITION":"linear"})
        call("set_timeline_values",save_id=target,frame=20,values={"POS_X":24,"TRANSITION":"linear"})
        left=snapshot("cross-left",9)
        middle=snapshot("cross-middle",10)
        right=snapshot("cross-right",11)
        assert left[1][0]<left[0][0] and right[1][0]>right[0][0]
        direction(left,-1)
        direction(right,1)
        coincident(middle)
        crossing_exact=equal_pose(middle,zero)
        print("native look-at animated crossing result",label,json.dumps({"exact":crossing_exact,
            "pixels":positive(middle,zero)}),flush=True)

        edit(0,frame=10)
        limit=call("add_modifier",save_id=owner,modifier="limit_rot")["modifier_save_id"]
        assert limit and limit!=modifier
        ids.append(limit)
        call("set_timeline_values",save_id=limit,frame=10,values={"LIMIT_ROT_MAX_ENABLED_Z":True,"LIMIT_ROT_MAX_Z":30})
        clamped=snapshot("limit-zero",10)
        coincident(clamped)
        assert read(owner)["values"]["LIMIT_ROT_MAX_ENABLED_Z"] and read(owner)["values"]["LIMIT_ROT_MAX_Z"]==30
        assert clamped[2]!=zero[2] and all(value>0 for value in positive(clamped,zero).values())
        angle=math.radians(30)
        near(clamped[2][0],[24*math.cos(angle)*parent_scale,-24*math.sin(angle),0])
        near(clamped[2][1],[24*math.sin(angle)*parent_scale,24*math.cos(angle),0])
        near(clamped[2][2],[0,0,24])
        edit(1,frame=10)
        limited=snapshot("limit-coincident",10)
        coincident(limited)
        limit_exact=equal_pose(limited,clamped)
        cases.append({"layout":label,"coincident":coincident_exact,"offset":offset_exact,"crossing":crossing_exact,"limit":limit_exact})
        print("native look-at coincident constrained result",label,json.dumps({"exact":limit_exact,
            "pixels":positive(limited,clamped)}),flush=True)
        saved=call("project_action",action="save")
        assert saved["saved"]
        project=Path(saved["path"])
        limit_authored=json.loads(project.read_bytes())
        assert next(row for row in limit_authored["timelines"] if row["id"]==owner)["keyframes"]["0"]["ROT_Z"]==45
        limit_key=next(row for row in limit_authored["timelines"] if row["id"]==limit)["keyframes"]["10"]
        assert limit_key["LIMIT_ROT_MAX_ENABLED_Z"] and limit_key["LIMIT_ROT_MAX_Z"]==30,limit_key
        assert call("project_action",action="open",path=str(project))["loaded"]
        restored=snapshot("limit-reopened",10)
        assert equal_pose(restored,limited) and read(owner)["values"]["LIMIT_ROT_MAX_Z"]==30
        assert call("configure_look_at",save_id=owner)["blend"]==1
    release(base)
assert not base.exists()
print("native look-at coincident controls "+json.dumps(cases,sort_keys=True),flush=True)
assert all(all(row["coincident"]) and row["offset"] and row["crossing"] and row["limit"] for row in cases),"native undefined look-at direction altered effective authored transform"
print("native exact coincident look-at preserves effective authored orientation, crossing, limits, render and history",flush=True)
