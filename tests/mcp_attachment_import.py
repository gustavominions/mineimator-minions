import argparse
import base64
import gzip
import json
import struct
import tempfile
import time
import urllib.request
import zlib
from pathlib import Path

from mcp_world_export import be, tag, compound, number, text, container, nlist, root, create_fixture, read_nbt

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



def create_world(base,modern):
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
    entries=[]
    expected={}
    specs=(("minecraft:item_frame",5,5,0,None),("minecraft:glow_item_frame",9,9,3,"minecraft:apple"),
           ("minecraft:painting",13,13,0,None))
    for index,(entity,x,z,rotation,item) in enumerate(specs,1):
        painting=entity=="minecraft:painting"
        pos=(x+0.5,80.5 if painting else 80.03125,z+0.5)
        anchor=tag(11,"block_pos",be("iiii",3,x,80,z)) if modern else b"".join(
            (number("TileX",x),number("TileY",80),number("TileZ",z)))
        fields=[text("id",entity),tag(11,"UUID",be("iiiii",4,0,0,0,index)),
                nlist("Pos",6,[be("d",v) for v in pos]),nlist("Motion",6,[be("d",0)]*3),
                nlist("Rotation",5,[be("f",0),be("f",0 if painting else -90)]),anchor]
        if painting:
            fields.extend((text("variant","minecraft:kebab"),number("facing" if modern else "Facing",0,1)))
        else:
            fields.extend((number("Facing",1,1),number("ItemRotation",rotation,1),tag(5,"ItemDropChance",be("f",1))))
            if item:
                fields.append(container("Item",text("id",item),number("count",1) if modern else number("Count",1,1)))
        entries.append(compound(*fields))
        expected[entity]=(pos,(x,80,z),rotation,item)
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

def exercise(base,modern):
    label="modern" if modern else "legacy"
    world,expected=create_world(base/label,modern)
    original={p:p.read_bytes() for p in world.rglob("*") if p.is_file()}
    call("project_action",action="new",name="attachments-"+label,folder=str(base/("project-"+label)))
    before=call("get_app_state")
    raw=base/(label+"-attachments.schem")
    result=call("export_world_schematic",world_path=str(world),dimension="overworld",start=[2,64,3],end=[16,81,16],output_path=str(raw))
    assert result["saved"] and Path(result["path"]).resolve()==raw.resolve(),result
    raw_bytes=raw.read_bytes()
    exported=read_nbt(gzip.decompress(raw_bytes))["Schematic"]
    assert (exported["Width"],exported["Height"],exported["Length"])==(14,17,13)
    entities={e["Id"]:e for e in exported["Entities"]}
    assert len(entities)==len(exported["Entities"])==3 and set(entities)==set(expected),entities
    for name,(pos,anchor,rotation,item) in expected.items():
        e=entities[name]
        assert e["Pos"]==[pos[0]-2,pos[1]-64,pos[2]-3],e
        data=e["Data"]
        localized=[anchor[0]-2,anchor[1]-64,anchor[2]-3]
        assert (data["block_pos"] if modern else [data[k] for k in ("TileX","TileY","TileZ")])==localized,data
        if name!="minecraft:painting":
            assert data["Facing"]==1 and data["ItemRotation"]==rotation and data["ItemDropChance"]==1,data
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
    imported=call("import_asset_to_scene",path=str(raw))
    assert imported["ok"] and imported["created_count"]>=1,imported
    ready(raw.name)
    call("set_playback",marker=0,playing=False)
    call("set_environment",sunlight_strength=0,ambient_color="#FFFFFF",sky_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False)
    project=Path(call("project_action",action="save")["path"])
    initial_bytes=project.read_bytes()
    doc=json.loads(initial_bytes)
    (opts.output_directory/(label+"-generated-scene.json")).write_bytes(initial_bytes)
    print("native attachment import scene "+json.dumps({"layout":label,"imported":imported,
        "timelines":[{k:r[k] for k in ("id","type","name","part_of","model","temp") if k in r}
                     for r in doc["timelines"]],
        "resources":[{k:r[k] for k in ("filename","type","scenery_tl_all_types","scenery_tl_types","scenery_tl_types_count_map") if k in r}
                     for r in doc["resources"]]},sort_keys=True),flush=True)
    rows=model_rows(doc)
    assert len(rows["painting"])==1 and rows["painting"][0][1]["variant"]=="painting_kebab",rows
    positive=painting_pixels(rows["painting"][0][0],label)
    saved=call("project_action",action="save")
    assert saved["saved"] and Path(saved["path"]).resolve()==project.resolve()
    project_bytes=project.read_bytes()
    assert call("project_action",action="open",path=str(project))["loaded"]
    ready(raw.name)
    reopened=model_rows(json.loads(project.read_bytes()))
    assert rows==reopened and project.read_bytes()==project_bytes and raw.read_bytes()==raw_bytes
    assert all(p.read_bytes()==data for p,data in original.items())
    print("native attachment import oracle "+json.dumps({"layout":label,"raw_entities":sorted(entities),
        "frame_rows":rows["item_frame"],"painting_rows":rows["painting"],"painting_visible_pixels":positive},sort_keys=True),flush=True)
    return rows["item_frame"]

with tempfile.TemporaryDirectory(prefix="minions-attachment-import-") as tmp:
    base=Path(tmp).resolve()
    results={label:exercise(base,modern) for label,modern in (("legacy",False),("modern",True))}
    for label,rows in results.items():
        assert len(rows)==2 and {state["variant"] for _,state in rows}=={"item_frame","glow_item_frame"},(label,rows)
    print("native legacy and modern frame materialization verified",flush=True)
