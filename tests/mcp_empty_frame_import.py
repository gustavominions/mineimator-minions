import argparse
import base64
import gzip
import json
import random
import struct
import tempfile
import time
import urllib.request
import zlib
from pathlib import Path

from mcp_world_export import be, tag, compound, number, text, array, container, nlist, root, create_fixture, read_nbt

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
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=120) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    if image:
        data=base64.b64decode(result["content"][1]["data"],validate=True)
        assert data.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II",data[16:24])==(192,128)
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



DIRECTIONS=((0,-1,0),(0,1,0),(0,0,-1),(0,0,1),(-1,0,0),(1,0,0))
ROTATIONS=((90,0,0),(-90,0,0),(0,0,270),(0,0,90),(0,0,0),(0,0,180))
START=(2,64,3)
END=(16,89,16)

def create_world(base,modern,painting_only=False):
    world,_=create_fixture(base)
    if modern:
        dimension=world/"dimensions"/"minecraft"/"overworld"
        dimension.mkdir(parents=True)
        (world/"region").rename(dimension/"region")
        level=root(container("Data",number("version",19133),number("DataVersion",5009),
            text("LevelName","attachment modern fixture"),
            container("spawn",text("dimension","minecraft:overworld"),tag(11,"pos",be("iiii",3,15,81,8)))))
        (world/"level.dat").write_bytes(gzip.compress(level,mtime=0))
    else:
        dimension=world
    specs=[]
    if not painting_only:
        for variant,z in (("minecraft:item_frame",4),("minecraft:glow_item_frame",9)):
            for facing,x in enumerate((3,5,7,9,11,13)):
                specs.append((variant,(x,85,z),facing,0,None,False))
        specs.extend((("minecraft:glow_item_frame",(3,85,13),1,3,"minecraft:apple",False),
                      ("minecraft:item_frame",(5,85,13),1,0,None,True)))
    specs.append(("minecraft:painting",(13,80,13),0,0,None,False))
    entries=[]
    expected={}
    for index,(entity,anchor,facing,rotation,item,invisible) in enumerate(specs,1):
        painting=entity=="minecraft:painting"
        if painting:
            pos=tuple(v+0.5 for v in anchor)
        else:
            pos=tuple(v+0.5-0.46875*n for v,n in zip(anchor,DIRECTIONS[facing]))
        anchor_tag=tag(11,"block_pos",be("iiii",3,*anchor)) if modern else b"".join(
            number(key,v) for key,v in zip(("TileX","TileY","TileZ"),anchor))
        fields=[text("id",entity),tag(11,"UUID",be("iiiii",4,0,0,0,index)),
                nlist("Pos",6,[be("d",v) for v in pos]),nlist("Motion",6,[be("d",0)]*3),
                nlist("Rotation",5,[be("f",0),be("f",0)]),anchor_tag]
        if painting:
            fields.extend((text("variant","minecraft:kebab"),number("facing" if modern else "Facing",0,1)))
        else:
            fields.extend((number("Facing",facing,1),number("ItemRotation",rotation,1),tag(5,"ItemDropChance",be("f",1)),
                           number("Fixed",1,1)))
            if invisible:
                fields.append(number("Invisible",1,1))
            if item:
                fields.append(container("Item",text("id",item),number("count",1) if modern else number("Count",1,1)))
        entries.append(compound(*fields))
        expected[index]=(entity,pos,anchor,facing,rotation,item,invisible)
    chunk=root(number("DataVersion",5009 if modern else 3700),tag(11,"Position",be("iii",2,0,0)),nlist("Entities",10,entries))
    payload=bytes([2])+zlib.compress(chunk)
    record=be("I",len(payload))+payload
    sectors=(len(record)+4095)//4096
    region=bytearray(8192)
    region[:4]=be("I",(2<<8)|sectors)
    region.extend(record+bytes(sectors*4096-len(record)))
    (dimension/"entities").mkdir()
    (dimension/"entities"/"r.0.0.mca").write_bytes(region)
    return world,expected

def ready(filename):
    deadline=time.monotonic()+90
    while time.monotonic()<deadline:
        app=call("get_app_state")
        matches=[r for r in call("list_resources")["resources"] if Path(r["filename"]).name==filename]
        if app["assets_ready"] and not app["window_state"] and len(matches)==1 and matches[0]["ready"]:
            return
        time.sleep(.25)
    raise AssertionError(("attachment import not ready",filename,matches,app))

def model_rows(document):
    ids={row["id"] for row in document["timelines"]}
    found={"painting":[],"item_frame":[]}
    for row in document["timelines"]:
        model=row.get("model")
        if not model or model.get("name") not in found:
            continue
        assert row.get("part_of") in ids,(row,"expected actual extracted scenery model")
        found[model["name"]].append((row["id"],model.get("state",{})))
    return found

def painting_pixels(sid,label):
    root=call("get_timeline",save_id=sid)
    children=[child for child in root.get("children",[]) if child.get("parent_save_id")==sid]
    assert len(children)==1,(label,"expected actual painting geometry part",root)
    part=children[0]["save_id"]
    live=call("get_timeline",save_id=part)
    assert live["parent_save_id"]==sid and live["type_id"]==3 and live["renderer_visibility"]["standard"],live
    center=list(live["world_pos"])
    assert len(center)==3 and center!=root["world_pos"],(root,live)
    cam=call("create_object",type="camera",name="attachment oracle camera")["save_id"]
    args=dict(camera_save_id=cam,renderer="standard",frame=0,width=192,height=128,samples=1)
    counts=[]
    for name,offset in (("north",(0,48,0)),("south",(0,-48,0)),("east",(48,0,0)),("west",(-48,0,0))):
        eye=[a+b for a,b in zip(center,offset)]
        directed=call("camera_look_at",save_id=cam,pos=eye,target=center)
        assert directed["target"]==center and directed["pos"]==eye,directed
        assert call("set_timeline_flags",save_id=part,hide=False)["hide"] is False
        visible=call("render_camera_frame",image=True,**args)
        assert png_rgba(visible)==png_rgba(call("render_camera_frame",image=True,**args))
        assert call("set_timeline_flags",save_id=part,hide=True)["hide"] is True
        hidden=call("render_camera_frame",image=True,**args)
        a,b=png_rgba(visible),png_rgba(hidden)
        counts.append(sum(a[i:i+4]!=b[i:i+4] for i in range(0,len(a),4)))
        (opts.output_directory/(label+"-"+name+"-painting.png")).write_bytes(visible)
        (opts.output_directory/(label+"-"+name+"-hidden.png")).write_bytes(hidden)
    assert call("set_timeline_flags",save_id=part,hide=False)["hide"] is False
    print("native attachment painting geometry "+json.dumps({"layout":label,"root_world":root["world_pos"],
        "part_world":center,"part":part,"visible_pixels":counts},sort_keys=True),flush=True)
    assert max(counts)>0,(label,"positive imported painting geometry produced no visible pixel change",counts)
    return counts

def export_fixture(base,label,modern,painting_only=False):
    world,expected=create_world(base/("world-"+label),modern,painting_only)
    original={p:p.read_bytes() for p in world.rglob("*") if p.is_file()}
    before=call("get_app_state")
    raw=base/(label+"-attachments.schem")
    result=call("export_world_schematic",world_path=str(world),dimension="overworld",start=list(START),end=list(END),output_path=str(raw))
    assert result["saved"] and Path(result["path"]).resolve()==raw.resolve(),result
    raw_bytes=raw.read_bytes()
    exported=read_nbt(gzip.decompress(raw_bytes))["Schematic"]
    assert (exported["Width"],exported["Height"],exported["Length"])==tuple(b-a for a,b in zip(START,END))
    entities={e["Data"]["UUID"][-1]:e for e in exported["Entities"]}
    assert len(entities)==len(exported["Entities"])==len(expected) and set(entities)==set(expected),entities
    for index,(name,pos,anchor,facing,rotation,item,invisible) in expected.items():
        e=entities[index]
        assert e["Id"]==name and e["Pos"]==[v-start for v,start in zip(pos,START)],e
        data=e["Data"]
        localized=[v-start for v,start in zip(anchor,START)]
        assert (data["block_pos"] if modern else [data[k] for k in ("TileX","TileY","TileZ")])==localized,data
        if name!="minecraft:painting":
            assert data["Facing"]==facing and data["ItemRotation"]==rotation and data["ItemDropChance"]==1 and data["Fixed"]==1,data
            assert bool(data.get("Invisible",0))==invisible,data
            if item:
                assert data["Item"]["id"]==item and data["Item"]["count" if modern else "Count"]==1,data
            else:
                assert "Item" not in data,data
        else:
            assert data["variant"]=="minecraft:kebab",data
    after=call("get_app_state")
    for key in ("project_name","project_folder","project_file","project_changed","timeline_count","selected_save_ids","timeline_marker","window_state","active_camera_save_id"):
        assert before.get(key)==after.get(key),(key,before.get(key),after.get(key))
    assert all(p.read_bytes()==data for p,data in original.items())
    return raw,raw_bytes,original,exported

def frames_by_face(document,hidden=False):
    rows=model_rows(document)
    assert len(rows["painting"])==1 and rows["painting"][0][1]["variant"]=="painting_kebab",rows
    assert len(rows["item_frame"])==12,rows
    by_id={r["id"]:r for r in document["timelines"]}
    assert not any(r["type"]=="item" for r in document["timelines"]),document["timelines"]
    found={}
    for sid,state in rows["item_frame"]:
        assert state["type"]=="normal" and state["variant"] in ("item_frame","glow_item_frame"),state
        row=by_id[sid]
        assert row["type"]=="special_block" and not row["animated"] and row["part_of"] in by_id
        values=row["default_values"]
        rot=tuple(float(values.get("ROT_"+axis,0))%360 for axis in "XYZ")
        choices=[i for i,r in enumerate(ROTATIONS) if rot==tuple(v%360 for v in r)]
        assert len(choices)==1,(sid,rot,choices)
        face=choices[0]
        key=(state["variant"],face)
        assert key not in found,(key,found)
        live=call("get_timeline",save_id=sid)
        children=[r for r in live["children"] if r.get("parent_save_id")==sid]
        assert len(children)==1 and by_id[children[0]["save_id"]]["type"]=="model_part",live
        part=children[0]["save_id"]
        geometry=call("get_timeline",save_id=part)
        assert geometry["renderer_visibility"]["standard"] and geometry["hide"] is hidden,geometry
        found[key]=(sid,part,live["world_pos"],geometry["world_pos"])
    for face in range(6):
        a=found[("item_frame",face)]
        b=found[("glow_item_frame",face)]
        for index in (2,3):
            delta=[round(x-y,4) for x,y in zip(b[index],a[index])]
            assert delta==[80,0,0],(face,index,delta,a,b)
    return rows["painting"][0][0],found

def hide_parts(found,show=None):
    for key,(_,part,_,_) in found.items():
        assert call("set_timeline_flags",save_id=part,hide=key!=show)["hide"]==(key!=show)

def frame_pixels(found,painting,label,expected_hidden=None):
    painting_part=call("get_timeline",save_id=painting)["children"][0]["save_id"]
    assert call("set_timeline_flags",save_id=painting_part,hide=True)["hide"]
    camera=call("create_object",type="camera",name="frame oracle camera")["save_id"]
    args=dict(camera_save_id=camera,renderer="standard",frame=0,width=192,height=128,samples=1)
    images={}
    for key,(_,part,_,center) in found.items():
        variant,face=key
        mc=DIRECTIONS[face]
        n=(mc[2],-mc[0],mc[1])
        eye=[v+d*48 for v,d in zip(center,n)]
        directed=call("camera_look_at",save_id=camera,pos=eye,target=center)
        assert directed["pos"]==eye and directed["target"]==center
        if expected_hidden is not None:
            untouched=call("render_camera_frame",image=True,**args)
            assert png_rgba(untouched)==expected_hidden[key][2],(label,key,"persisted authored hide did not render hidden")
        hide_parts(found,key)
        visible=call("render_camera_frame",image=True,**args)
        assert png_rgba(visible)==png_rgba(call("render_camera_frame",image=True,**args))
        assert call("set_timeline_flags",save_id=part,hide=True)["hide"]
        hidden=call("render_camera_frame",image=True,**args)
        a,b=png_rgba(visible),png_rgba(hidden)
        changed=sum(a[i:i+4]!=b[i:i+4] for i in range(0,len(a),4))
        assert changed>0,(label,key,center)
        images[key]=(a,changed,b)
        (opts.output_directory/(label+"-"+variant+"-"+str(face)+".png")).write_bytes(visible)
    for face in range(6):
        assert images[("item_frame",face)][0]!=images[("glow_item_frame",face)][0]
    hide_parts(found)
    assert not call("set_timeline_flags",save_id=painting_part,hide=False)["hide"]
    print("native empty attachment rendered "+json.dumps({"layout":label,
        "faces":{variant+":"+str(face):value[1] for (variant,face),value in images.items()}},sort_keys=True),flush=True)
    return images

def configure():
    call("set_playback",marker=0,playing=False)
    call("set_environment",sunlight_strength=0,ambient_color="#FFFFFF",sky_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False)

def import_scene(path):
    result=call("import_asset_to_scene",path=str(path))
    assert result["ok"] and result["created_count"]>=1,result
    ready(path.name)
    return result

def exercise(base,modern):
    label="modern" if modern else "legacy"
    call("project_action",action="new",name="attachments-"+label,folder=str(base/("project-"+label)))
    raw,raw_bytes,original,exported=export_fixture(base,label,modern)
    assert len(exported["Entities"])==15
    source=raw
    if modern:
        nbt=gzip.decompress(raw_bytes)
        assert nbt[-1:]==b"\0"
        extra=random.Random(314159).randbytes(65536)
        source=base/(label+"-async.schem")
        expanded=nbt[:-1]+array("minions_fixture_padding",extra)+b"\0"
        source.write_bytes(gzip.compress(expanded,mtime=0))
        decoded=read_nbt(expanded)
        assert decoded["Schematic"]==exported and decoded["minions_fixture_padding"]==extra
        assert source.stat().st_size>50*1024
    else:
        assert source.stat().st_size<50*1024
    source_bytes=source.read_bytes()
    before=call("get_app_state")
    resources_before=call("list_resources")["resources"]
    imported=import_scene(source)
    loaded=call("get_app_state")
    delta=loaded["timeline_count"]-before["timeline_count"]
    print("native empty attachment import "+json.dumps({"layout":label,"source_size":len(source_bytes),
        "initial_created":imported["created_count"],"final_created":delta},sort_keys=True),flush=True)
    assert delta==1+13*2,(label,imported,loaded)
    assert (imported["created_count"]<delta) if modern else (imported["created_count"]==delta)
    project=Path(call("project_action",action="save")["path"])
    doc=json.loads(project.read_bytes())
    painting,found=frames_by_face(doc)
    semantic={key:value[2:] for key,value in found.items()}
    assert call("history_action",action="undo")["ok"]
    assert call("get_app_state")["timeline_count"]==before["timeline_count"]
    assert call("list_resources")["resources"]==resources_before
    assert call("history_action",action="redo")["ok"]
    ready(source.name)
    assert call("get_app_state")["timeline_count"]==loaded["timeline_count"]
    saved=call("project_action",action="save")
    assert saved["saved"]
    doc=json.loads(project.read_bytes())
    painting,found=frames_by_face(doc)
    assert {key:value[2:] for key,value in found.items()}==semantic
    print("native empty attachment import undo redo "+label,flush=True)
    configure()
    images=frame_pixels(found,painting,label)
    painting_positive=painting_pixels(painting,label)
    saved=call("project_action",action="save")
    assert saved["saved"] and Path(saved["path"]).resolve()==project.resolve()
    project_bytes=project.read_bytes()
    cached=project.parent/source.name
    cache=Path(str(cached)+".meshcache")
    assert cached.is_file() and cached.read_bytes()==source_bytes and cache.is_file() and not cache.is_symlink(),(cached,cache)
    cache.unlink()
    assert call("project_action",action="open",path=str(project))["loaded"]
    ready(source.name)
    reopened=frames_by_face(json.loads(project.read_bytes()),hidden=True)
    assert reopened==(painting,found) and project.read_bytes()==project_bytes
    assert cache.is_file(),cache
    regenerated=frame_pixels(found,painting,label+"-reopened",images)
    print("native empty attachment reopened authored hide exact before geometry edits "+label,flush=True)
    assert regenerated==images
    assert painting_pixels(painting,label+"-reopened")==painting_positive
    assert call("project_action",action="save")["saved"]
    assert raw.read_bytes()==raw_bytes and source.read_bytes()==source_bytes and all(p.read_bytes()==data for p,data in original.items())
    print("native empty attachment regenerated stable IDs and exact renders "+label,flush=True)

    call("project_action",action="new",name="painting-control-"+label,folder=str(base/("control-"+label)))
    control,control_bytes,control_original,_=export_fixture(base,label+"-painting-only",modern,True)
    import_scene(control)
    configure()
    control_project=Path(call("project_action",action="save")["path"])
    control_rows=model_rows(json.loads(control_project.read_bytes()))
    assert not control_rows["item_frame"] and len(control_rows["painting"])==1
    assert painting_pixels(control_rows["painting"][0][0],label+"-control")==painting_positive
    for direction in ("north","south","east","west"):
        for suffix in ("painting","hidden"):
            a=opts.output_directory/(label+"-"+direction+"-"+suffix+".png")
            b=opts.output_directory/(label+"-control-"+direction+"-"+suffix+".png")
            assert png_rgba(a.read_bytes())==png_rgba(b.read_bytes()),(label,direction,suffix)
    assert control.read_bytes()==control_bytes and all(p.read_bytes()==data for p,data in control_original.items())
    assert call("project_action",action="save")["saved"]
    print("native empty attachment painting unchanged "+label,flush=True)

with tempfile.TemporaryDirectory(prefix="minions-empty-frame-import-") as tmp:
    base=Path(tmp).resolve()
    for modern in (False,True):
        exercise(base,modern)
    print("native empty normal/glow frames all six directions, filled/invisible absent, raw NBT, undo redo regeneration and painting exact",flush=True)
    active=call("get_app_state")
    assert active["project_folder"] and Path(active["project_folder"]).resolve().is_relative_to(base),active
    release=Path(tempfile.mkdtemp(prefix=".empty-frame-release-",dir=opts.output_directory.resolve())).resolve()
    assert not release.is_relative_to(base)
    call("project_action",action="new",name="empty-frame-release",folder=str(release))
    deadline=time.monotonic()+30
    idle=0
    while time.monotonic()<deadline:
        state=call("get_app_state")
        diagnostics=call("get_asset_diagnostics")
        resources=call("list_resources")["resources"]
        if (state["assets_ready"] and not state["window_state"] and not state["placing"] and
            not state["timeline_playing"] and not state["project_changed"] and state["timeline_count"]==0 and
            not state["selected_save_ids"] and Path(state["project_folder"]).resolve()==release and
            Path(state["project_file"]).resolve()==release/"empty-frame-release.miproject" and
            not diagnostics["project_loading"] and
            not any(Path(row["filename"]).suffix.lower()==".schem" for row in resources)):
            idle+=1
            if idle==2:
                break
        else:
            idle=0
        time.sleep(.25)
    assert idle==2,("empty frame fixture project not released",state,diagnostics,resources)
    print("native empty attachment disposable project released before temporary cleanup",flush=True)
assert not base.exists(),base
print("native empty attachment temporary fixture cleanup exact",flush=True)
