import argparse
import base64
import gzip
import hashlib
import json
import struct
import tempfile
import time
import urllib.request
from pathlib import Path

from mcp_world_export import be, tag, compound, number, text, array, container, nlist, root, string

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--painting-output", type=Path)
opts=parser.parse_args()
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0


def call(name, /, *, image=False, **args):
    global rid
    rid+=1
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
          "params":{"name":name,"arguments":args}}).encode(),
          headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=120) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    if image:
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II",png[16:24])==(192,128)
        return png
    return json.loads(result["content"][0]["text"])



start=(2,64,2)
end=(10,67,6)
dimensions=tuple(b-a for a,b in zip(start,end))
paintings=(("kebab",0,(4.5,65.5,4.03125),(4,65,4)),
           ("aztec",2,(7.5,65.5,2.96875),(7,65,2)))


def painting_tag(index,local=False):
    variant,facing,position,anchor=paintings[index]
    if local:
        position=tuple(v-a for v,a in zip(position,start))
        anchor=tuple(v-a for v,a in zip(anchor,start))
    return compound(text("Id" if local else "id","minecraft:painting"),
                    tag(11,"UUID",be("iiiii",4,0,0,0,index+1)),
                    nlist("Pos",6,[be("d",v) for v in position]),
                    nlist("Motion",6,[be("d",0)]*3),
                    nlist("Rotation",5,[be("f",facing*90),be("f",0)]),
                    number("TileX",anchor[0]),number("TileY",anchor[1]),number("TileZ",anchor[2]),
                    text("variant","minecraft:"+variant),number("facing",facing,1))


def wall_schematic(with_paintings):
    width,height,length=dimensions
    indices=bytes(int(z==1) for y in range(height) for z in range(length) for x in range(width))
    return root(number("Version",2),number("DataVersion",3700),
                number("Width",width,2),number("Height",height,2),number("Length",length,2),
                tag(11,"Offset",be("iiii",3,0,0,0)),number("PaletteMax",2),
                container("Palette",number("minecraft:air",0),number("minecraft:white_concrete",1)),
                array("BlockData",indices),nlist("BlockEntities",10),
                nlist("Entities",10,[painting_tag(i,True) for i in range(len(paintings))] if with_paintings else ()),
                name="Schematic")


def write_region(path,data):
    import zlib
    payload=bytes([2])+zlib.compress(data)
    record=be("I",len(payload))+payload
    sectors=(len(record)+4095)//4096
    region=bytearray(8192)
    region[:4]=be("I",(2<<8)|sectors)
    region.extend(record+bytes(sectors*4096-len(record)))
    path.parent.mkdir(parents=True,exist_ok=True)
    path.write_bytes(region)


def world_fixture(directory):
    world=directory/"world"
    world.mkdir()
    level=root(container("Data",number("version",19133),number("DataVersion",3700),
                         text("LevelName","Painting roundtrip QA"),number("SpawnX",5),
                         number("SpawnY",65),number("SpawnZ",4)))
    (world/"level.dat").write_bytes(gzip.compress(level,mtime=0))
    words=[0]*256
    for y in range(3):
        for x in range(start[0],end[0]):
            index=y*256+3*16+x
            words[index//16]|=1<<((index%16)*4)
    section=compound(number("Y",4,1),
        container("block_states",nlist("palette",10,[compound(text("Name","minecraft:air")),
                                     compound(text("Name","minecraft:white_concrete"))]),
                  tag(12,"data",be("i",256)+be("q"*256,*words))),
        container("biomes",nlist("palette",8,[string("minecraft:plains")])),
        array("SkyLight",bytes([255])*2048),array("BlockLight",bytes(2048)))
    chunk=root(number("DataVersion",3700),number("xPos",0),number("zPos",0),number("yPos",-4),
               text("Status","minecraft:full"),nlist("sections",10,[section]),nlist("block_entities",10))
    write_region(world/"region"/"r.0.0.mca",chunk)
    entities=root(number("DataVersion",3700),tag(11,"Position",be("iii",2,0,0)),
                  nlist("Entities",10,[painting_tag(i) for i in range(len(paintings))]))
    write_region(world/"entities"/"r.0.0.mca",entities)
    return world


def wait_ready(filename):
    deadline=time.monotonic()+60
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        matches=[r for r in resources if Path(r["filename"]).name==filename]
        if app["assets_ready"] and not app["window_state"] and len(matches)==1 and matches[0]["ready"]:
            return
        time.sleep(.25)
    raise AssertionError(("painting scenery did not become ready",filename,resources,app))


def painting_rows(document):
    result={}
    templates={t["id"]:t for t in document["templates"]}
    for row in document["timelines"]:
        if row["type"]!="special_block":
            continue
        model=row.get("model") or templates.get(row.get("temp"),{}).get("model",{})
        variant=model.get("state",{}).get("variant","")
        if not variant.startswith("painting_"):
            continue
        assert variant not in result,row
        live=call("get_timeline",save_id=row["id"])
        result[variant]={"model":model,"position":live["world_pos"],
                         "rotation":row["default_values"].get("ROT_Z",0)}
    return result


def exercise(directory,label,source,reference=None):
    source_bytes=source.read_bytes()
    call("project_action",action="new",name=label,folder=str(directory/label))
    assert call("get_app_state")["assets_ready"]
    imported=call("import_asset_to_scene",path=str(source))
    assert imported["ok"] and imported["created_count"]>=1,imported
    wait_ready(source.name)
    call("set_playback",marker=0,playing=False)
    call("set_environment",sunlight_strength=0,ambient_color="#FFFFFF",sky_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False)
    path=Path(call("project_action",action="save")["path"])
    document=json.loads(path.read_bytes())
    rows=painting_rows(document)
    print("native painting state",label,json.dumps(rows),flush=True)
    if reference is None:
        assert set(rows)=={"painting_kebab","painting_aztec"},("expected native painting models",rows,document["timelines"])
        assert (rows["painting_kebab"]["rotation"]-rows["painting_aztec"]["rotation"])%360==180,rows
        assert rows["painting_kebab"]["position"]!=rows["painting_aztec"]["position"],rows
        reference=rows
    camera=call("create_object",type="camera",name="painting camera")["save_id"]
    images={}
    for variant,row in reference.items():
        pos=row["position"]
        center=[pos[0],pos[1],pos[2]+8]
        for direction,offset in (("neg-y",(0,-40,0)),("neg-x",(-40,0,0)),
                                 ("pos-x",(40,0,0)),("pos-y",(0,40,0))):
            eye=[a+b for a,b in zip(center,offset)]
            call("camera_look_at",save_id=camera,pos=eye,target=center)
            png=call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                     frame=0,width=192,height=128,samples=1)
            images[(variant,direction)]=png
            if opts.painting_output:
                opts.painting_output.mkdir(parents=True,exist_ok=True)
                (opts.painting_output/f"{label}-{variant}-{direction}.png").write_bytes(png)
    saved=Path(call("project_action",action="save")["path"])
    assert source.read_bytes()==source_bytes
    assert call("project_action",action="open",path=str(saved))["loaded"]
    wait_ready(source.name)
    assert painting_rows(json.loads(saved.read_bytes()))==rows,(label,rows)
    return rows,images


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-painting-sponge-") as tmp:
    from mcp_world_export import read_nbt
    directory=Path(tmp)
    world=world_fixture(directory)
    before={p:p.read_bytes() for p in world.rglob("*") if p.is_file()}
    flat=directory/"flat.schem"
    flat.write_bytes(gzip.compress(wall_schematic(True),mtime=0))
    empty=directory/"wall.schem"
    empty.write_bytes(gzip.compress(wall_schematic(False),mtime=0))
    control,control_images=exercise(directory,"flat",flat)
    wall,wall_images=exercise(directory,"wall",empty,control)
    assert not wall,wall
    for variant in control:
        assert any(control_images[(variant,d)]!=wall_images[(variant,d)]
                   for d in ("neg-y","neg-x","pos-x","pos-y")),("painting did not visibly render",variant)
    source=directory/"exported.schem"
    before_app=call("get_app_state")
    result=call("export_world_schematic",world_path=str(world),dimension="overworld",
                start=list(start),end=list(end),output_path=str(source))
    assert result["saved"] and Path(result["path"])==source,result
    after_app=call("get_app_state")
    for key in ("project_name","project_folder","project_file","project_changed","timeline_count",
                "selected_save_ids","timeline_marker","window_state","active_camera_save_id"):
        assert before_app.get(key)==after_app.get(key),(key,before_app.get(key),after_app.get(key))
    doc=read_nbt(gzip.decompress(source.read_bytes()))["Schematic"]
    assert doc["Version"]==3 and doc["DataVersion"]==3700
    assert (doc["Width"],doc["Height"],doc["Length"])==dimensions
    block_names={index:name for name,index in doc["Blocks"]["Palette"].items()}
    assert [block_names[i] for i in doc["Blocks"]["Data"]]==["minecraft:white_concrete" if z==1 else "minecraft:air" for y in range(dimensions[1]) for z in range(dimensions[2]) for x in range(dimensions[0])],doc["Blocks"]["Palette"]
    entities=doc["Entities"]
    assert len(entities)==2,entities
    exported={row["Data"]["variant"]:row for row in entities}
    for variant,facing,position,anchor in paintings:
        row=exported["minecraft:"+variant]
        assert row["Id"]=="minecraft:painting" and "id" not in row["Data"],row
        assert row["Pos"]==[v-a for v,a in zip(position,start)],row
        assert row["Data"]["facing"]==facing,row
        assert [row["Data"]["Tile"+a] for a in "XYZ"]==[v-a for v,a in zip(anchor,start)],row
    print("native painting export wrapper",json.dumps(entities),flush=True)
    imported,imported_images=exercise(directory,"exported",source,control)
    assert all(p.read_bytes()==data for p,data in before.items())
    review={"flat":control,"wall":wall,"exported":imported,
            "flat_png":{f"{i}-{d}":hashlib.sha256(v).hexdigest() for (i,d),v in control_images.items()},
            "wall_png":{f"{i}-{d}":hashlib.sha256(v).hexdigest() for (i,d),v in wall_images.items()},
            "exported_png":{f"{i}-{d}":hashlib.sha256(v).hexdigest() for (i,d),v in imported_images.items()},
            "wrapper":entities}
    print("native sponge painting review",json.dumps(review),flush=True)
    if opts.painting_output:
        (opts.painting_output/"review.json").write_text(json.dumps(review,indent=2),encoding="utf-8")
    assert imported==control,review
    assert imported_images==control_images,review
print("native sponge painting export preserves variant, facing, position and rendered import",flush=True)
