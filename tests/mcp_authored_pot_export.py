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
parser.add_argument("--pot-output", type=Path)
opts=parser.parse_args()
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
sides=("front","left","right","back")
items=("angler","archer","arms_up","blade")
full=dict(zip(sides,items))
partial={"front":"angler","right":"arms_up"}
variants=(full,partial,{})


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


def item(name):
    return "minecraft:"+name+"_pottery_sherd" if name else "minecraft:brick"


def schematic(modern):
    entries=[]
    for x,spec in zip((0,8,16),variants):
        if modern:
            sherds=container("sherds",*(container(side,text("id",item(spec[side])),number("count",1))
                                        for side in sides if side in spec))
        else:
            sherds=nlist("sherds",8,[string(item(spec.get(side))) for side in sides])
        entries.append(compound(text("Id","minecraft:decorated_pot"),
                                tag(11,"Pos",be("iiii",3,x,0,0)),container("Data",sherds)))
    indices=bytes(1 if x in (0,8,16) else 0 for x in range(17))
    return root(container("Schematic",number("Version",3),number("DataVersion",5009 if modern else 3700),
                number("Width",17,2),number("Height",1,2),number("Length",1,2),
                tag(11,"Offset",be("iiii",3,0,0,0)),
                container("Blocks",container("Palette",number("minecraft:air",0),
                    number("minecraft:decorated_pot[facing=north,waterlogged=false,cracked=false]",1)),
                    array("Data",indices),nlist("BlockEntities",10,entries)),
                nlist("Entities",10)))


def wait_ready(filename):
    deadline=time.monotonic()+60
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        matches=[r for r in resources if Path(r["filename"]).name==filename]
        if app["assets_ready"] and not app["window_state"] and len(matches)==1 and matches[0]["ready"]:
            return
        time.sleep(.25)
    raise AssertionError(("pot scenery resource did not become ready",filename,resources,app))


def pot_states(document):
    templates={t["id"]:t for t in document["templates"]}
    pots=[]
    for row in document["timelines"]:
        if row.get("block_build_name")!="decorated_pot":
            continue
        model=row.get("model")
        if not model:
            model=templates[row["temp"]]["model"]
        values=model["state"]
        face={side:values["sherd_"+side] for side in sides}
        live=call("get_timeline",save_id=row["id"])
        pots.append((live["world_pos"],row["id"],face,model["name"]))
    pots.sort(key=lambda p:-p[0][1])
    assert len(pots)==3,("expected all three extracted native decorated pots",pots,document["timelines"])
    assert len({p[0][0] for p in pots})==1 and len({p[0][2] for p in pots})==1,pots
    assert [pots[i][0][1]-pots[i+1][0][1] for i in range(2)]==[128,128],pots
    return pots


def exercise(directory,label,source,native_export=False):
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
    pots=pot_states(document)
    camera=call("create_object",type="camera",name="pot camera")["save_id"]
    images={}
    for variant,(pos,sid,face,model) in enumerate(pots):
        for _,other,_,_ in pots:
            call("set_timeline_flags",save_id=other,hide=other!=sid)
        center=[pos[0],pos[1],pos[2]+5]
        for side,offset in zip(sides,((0,-40,0),(-40,0,0),(40,0,0),(0,40,0))):
            eye=[a+b for a,b in zip(center,offset)]
            call("camera_look_at",save_id=camera,pos=eye,target=center)
            png=call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                     frame=0,width=192,height=128,samples=1)
            images[(variant,side)]=png
            if opts.pot_output:
                opts.pot_output.mkdir(parents=True,exist_ok=True)
                (opts.pot_output/f"{label}-{variant}-{side}.png").write_bytes(png)
    for _,sid,_,_ in pots:
        call("set_timeline_flags",save_id=sid,hide=False)
    rows=[{"position":p[0],"face":p[2],"model":p[3]} for p in pots]
    assert source.read_bytes()==source_bytes
    saved=Path(call("project_action",action="save")["path"])
    if native_export:
        assert opts.pot_output
        opts.pot_output.mkdir(parents=True,exist_ok=True)
        before=call("get_app_state")
        project_bytes=saved.read_bytes()
        request=opts.pot_output/"request"
        assert not request.exists()
        request.write_text("export\n",encoding="utf-8")
        deadline=time.monotonic()+45
        complete=opts.pot_output/"complete"
        while time.monotonic()<deadline:
            if complete.exists() and complete.read_text()=="ok\n":
                break
            time.sleep(.1)
        else:
            raise AssertionError("native authored scenery export did not finish")
        exported=opts.pot_output/"authored.schem"
        assert exported.is_file() and exported.stat().st_size>0
        after=call("get_app_state")
        for key in ("project_name","project_folder","project_file","project_changed","timeline_count",
                    "selected_save_ids","timeline_marker","window_state","active_camera_save_id"):
            assert before.get(key)==after.get(key),(key,before.get(key),after.get(key))
        assert saved.read_bytes()==project_bytes and source.read_bytes()==source_bytes
    assert call("project_action",action="open",path=str(saved))["loaded"]
    wait_ready(source.name)
    reopened=pot_states(json.loads(saved.read_bytes()))
    assert [{"position":p[0],"face":p[2],"model":p[3]} for p in reopened]==rows
    return rows,images



def raw_snapshot_control(directory):
    import zlib
    world=directory/"raw-world"
    region_dir=world/"region"
    region_dir.mkdir(parents=True)
    level=root(container("Data",number("version",19133),number("DataVersion",3700),
                         text("LevelName","Raw pot snapshot QA"),number("SpawnX",0),
                         number("SpawnY",64),number("SpawnZ",0)))
    (world/"level.dat").write_bytes(gzip.compress(level,mtime=0))
    words=[1]+[0]*255
    section=compound(number("Y",4,1),
        container("block_states",nlist("palette",10,[compound(text("Name","minecraft:air")),
            compound(text("Name","minecraft:decorated_pot"),container("Properties",
                text("facing","north"),text("waterlogged","false"),text("cracked","false")))]),
            tag(12,"data",be("i",256)+be("q"*256,*words))),
        container("biomes",nlist("palette",8,[string("minecraft:plains")])),
        array("SkyLight",bytes([255])*2048),array("BlockLight",bytes(2048)))
    old_sherds=[item(full[side]) for side in sides]
    entity=compound(text("id","minecraft:decorated_pot"),number("x",0),number("y",64),number("z",0),
                    nlist("sherds",8,[string(v) for v in old_sherds]))
    chunk=root(number("DataVersion",3700),number("xPos",0),number("zPos",0),number("yPos",-4),
               text("Status","minecraft:full"),nlist("sections",10,[section]),nlist("block_entities",10,[entity]))
    record=bytes([2])+zlib.compress(chunk)
    record=be("I",len(record))+record
    sectors=(len(record)+4095)//4096
    region=bytearray(8192)
    region[:4]=be("I",(2<<8)|sectors)
    region.extend(record+bytes(sectors*4096-len(record)))
    (region_dir/"r.0.0.mca").write_bytes(region)
    before={p:p.read_bytes() for p in world.rglob("*") if p.is_file()}
    source=opts.pot_output/"raw-world.schem"
    result=call("export_world_schematic",world_path=str(world),dimension="overworld",
                start=[0,64,0],end=[1,65,1],output_path=str(source))
    assert result["saved"],result
    from mcp_world_export import read_nbt
    doc=read_nbt(gzip.decompress(source.read_bytes()))["Schematic"]
    assert doc["DataVersion"]==3700
    entities=doc["Blocks"]["BlockEntities"]
    assert len(entities)==1 and entities[0]["Id"]=="minecraft:decorated_pot",entities
    assert entities[0]["Pos"]==[0,0,0] and entities[0]["Data"]["sherds"]==old_sherds,entities
    assert all(p.read_bytes()==data for p,data in before.items())
    print("raw old world pot snapshot unchanged",json.dumps(entities),flush=True)


assert call("get_app_state")["assets_ready"] and opts.pot_output
with tempfile.TemporaryDirectory(prefix="minions-authored-pot-export-") as tmp:
    from mcp_world_export import read_nbt
    directory=Path(tmp)
    source=directory/"source.schem"
    source.write_bytes(gzip.compress(schematic(True),mtime=0))
    control,control_images=exercise(directory,"source",source,True)
    assert control[0]["face"]==full,control
    assert control[1]["face"]=={side:full[side] if side in partial else "none" for side in sides},control
    assert control[2]["face"]==dict.fromkeys(sides,"none"),control
    assert all(control_images[(0,side)]!=control_images[(2,side)] for side in sides)
    exported=opts.pot_output/"authored.schem"
    doc=read_nbt(gzip.decompress(exported.read_bytes()))["Schematic"]
    assert doc["Version"]==3 and doc["DataVersion"]==5009,doc["DataVersion"]
    entities=sorted(doc["Blocks"]["BlockEntities"],key=lambda row:row["Pos"][0])
    assert len(entities)==3 and all(row["Id"]=="minecraft:decorated_pot" for row in entities),entities
    assert [row["Pos"] for row in entities]==[[0,0,0],[8,0,0],[16,0,0]],entities
    print("native authored pot emitted sherd tags",json.dumps(entities),flush=True)
    imported,imported_images=exercise(directory,"authored",exported)
    raw_snapshot_control(directory)
    review={"source":control,"reimported":imported,"entities":entities,
            "source_png":{f"{i}-{s}":hashlib.sha256(v).hexdigest() for (i,s),v in control_images.items()},
            "reimported_png":{f"{i}-{s}":hashlib.sha256(v).hexdigest() for (i,s),v in imported_images.items()}}
    print("native authored pot export review",json.dumps(review),flush=True)
    (opts.pot_output/"review.json").write_text(json.dumps(review,indent=2),encoding="utf-8")
    assert imported==control,review
    assert imported_images==control_images,review
    for row,spec in zip(entities,variants):
        expected={side:{"id":item(name),"count":1} for side,name in spec.items()}
        assert row["Data"]["sherds"]==expected,("26.3 authored export must use named item stacks",row,expected)
print("native authored 26.3 pot export uses named item stacks and preserves rendered reimport",flush=True)
