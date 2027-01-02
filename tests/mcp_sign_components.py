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
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--sign-output",type=Path)
parser.add_argument("--translate-fallback",action="store_true")
opts=parser.parse_args()
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
literal={
    "front": ["front",'["hi"]','"ok"','{"text":"a"}'],
    "back": ["back",'["yo"]','"b"','{}'],
}
styled={
    "front": [{"text":"control front","bold":True},
              {"text":"prefix","extra":[{"text":"1","color":"red"}]},
              {"text":"plain"},{"text":"tail"}],
    "back": [{"text":"control back","italic":True},
             {"text":"prefix","extra":[{"text":"2","color":"blue"}]},
             {"text":"plain"},{"text":"tail"}],
}
expected={
    0:{key:"\n".join(lines) for key,lines in literal.items()},
    1:{"front":"control front\nprefix1\nplain\ntail",
       "back":"control back\nprefix2\nplain\ntail"},
}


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


def component(value):
    if "text" in value:
        tags=[text("text",value["text"])]
    elif "selector" in value:
        tags=[text("selector",value["selector"])]
    else:
        tags=[text("translate",value["translate"]),text("fallback",value["fallback"]),
              nlist("with",10,[component(v) for v in value["with"]])]
    for key in ("bold","italic"):
        if key in value:
            tags.append(number(key,int(value[key]),1))
    if "color" in value:
        tags.append(text("color",value["color"]))
    if "extra" in value:
        tags.append(nlist("extra",10,[component(v) for v in value["extra"]]))
    return compound(*tags)


def face_data(name,lines,modern,complex_text):
    if modern and complex_text:
        messages=nlist("messages",10,[component(v) for v in lines])
    elif modern:
        messages=nlist("messages",8,[string(v) for v in lines])
    else:
        messages=nlist("messages",8,[string(json.dumps(v,separators=(",",":"))) for v in lines])
    return container(name+"_text",messages,text("color","black" if name=="front" else "blue"),
                     number("has_glowing_text",0,1))


def schematic(modern,version=None,include_version=True,cases=None):
    entities=[]
    for x,faces,complex_text in (cases if cases is not None else ((0,literal,False),(8,styled,True))):
        data=[face_data(name,lines,modern,complex_text) for name,lines in faces.items()]
        entities.append(compound(text("Id","minecraft:sign"),tag(11,"Pos",be("iiii",3,x,0,0)),
                                 container("Data",*data,number("is_waxed",0,1))))
    indices=bytes(1 if x in (0,8) else 0 for x in range(9))
    data_version=number("DataVersion",version if version is not None else 5009 if modern else 3700)
    return root(container("Schematic",number("Version",3),*((data_version,) if include_version else ()),
                number("Width",9,2),number("Height",1,2),number("Length",1,2),
                tag(11,"Offset",be("iiii",3,0,0,0)),
                container("Blocks",container("Palette",number("minecraft:air",0),
                    number("minecraft:oak_sign[rotation=0,waterlogged=false]",1)),
                    array("Data",indices),nlist("BlockEntities",10,entities)),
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
    raise AssertionError(("sign scenery did not become ready",filename,resources,app))


def sign_states(document,spacing=128):
    signs=[]
    for row in document["timelines"]:
        if row["type"]!="special_block" or row.get("block_build_name")!="sign":
            continue
        assert row["model"]=={"name":"sign","state":{"wood":"oak","variant":"standing"}},row
        faces={}
        for child in document["timelines"]:
            if child.get("part_of")!=row["id"] or child["type"]!="text":
                continue
            live=call("get_timeline",save_id=child["id"])
            assert child["animated"] is False and live["animated"] is False,(child,live)
            assert "TEXT" not in child["current_values"],child
            value=child["default_values"]["TEXT"]
            assert isinstance(value,str) and live["values"].get("TEXT",value)==value,(child,live)
            first=value.split("\n",1)[0]
            side="front" if first.endswith("front") else "back" if first.endswith("back") else None
            assert side and side not in faces,(row,child,value)
            faces[side]=value
        assert set(faces)=={"front","back"},(row,faces)
        pos=call("get_timeline",save_id=row["id"])["world_pos"]
        signs.append((pos,row["id"],faces))
    signs.sort(key=lambda p:-p[0][1])
    assert len(signs)==2,("expected native sign blocks",signs,document["timelines"])
    assert signs[0][0][0]==signs[1][0][0] and signs[0][0][2]==signs[1][0][2]
    assert signs[0][0][1]-signs[1][0][1]==spacing,signs
    return signs


def exercise(directory,modern,label=None,version=None,include_version=True,cases=None,history=False):
    if label is None:
        label="modern" if modern else "legacy"
    source=directory/(label+".schem")
    source.write_bytes(gzip.compress(schematic(modern,version,include_version,cases),mtime=0))
    source_bytes=source.read_bytes()
    call("project_action",action="new",name=label,folder=str(directory/label))
    assert call("get_app_state")["assets_ready"]
    imported=call("import_asset_to_scene",path=str(source))
    assert imported["ok"] and imported["created_count"]>=1,imported
    wait_ready(source.name)
    if history:
        from mcp_world_export import read_nbt
        raw=read_nbt(gzip.decompress(source_bytes))
        sch=raw.get("Schematic",raw)
        assert sch["DataVersion"]==(5009 if modern else 3700),sch
        entries=sch["Blocks"]["BlockEntities"]
        assert len(entries)==2,entries
        for entry,(_,faces,_) in zip(entries,cases):
            for side,lines in faces.items():
                messages=entry["Data"][side+"_text"]["messages"]
                assert (messages if modern else [json.loads(m) for m in messages])==lines,(label,side,messages,lines)
        first=Path(call("project_action",action="save")["path"])
        original=[{"position":p[0],"faces":p[2]} for p in sign_states(json.loads(first.read_bytes()))]
        assert call("history_action",action="undo")["ok"]
        assert all(Path(r["filename"]).name!=source.name for r in call("list_resources")["resources"])
        assert call("history_action",action="redo")["ok"]
        wait_ready(source.name)
        second=Path(call("project_action",action="save")["path"])
        assert [{"position":p[0],"faces":p[2]} for p in sign_states(json.loads(second.read_bytes()))]==original
        assert source.read_bytes()==source_bytes
        print("SIGN_TRANSLATE_SOURCE case="+label+" args=1 history=1 source=1",flush=True)
    call("set_playback",marker=0,playing=False)
    call("set_environment",sunlight_strength=0,ambient_color="#FFFFFF",sky_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False)
    path=Path(call("project_action",action="save")["path"])
    signs=sign_states(json.loads(path.read_bytes()))
    camera=call("create_object",type="camera",name="sign camera")["save_id"]
    images={}
    for variant,(pos,sid,faces) in enumerate(signs):
        for _,other,_ in signs:
            call("set_timeline_flags",save_id=other,hide=other!=sid)
        center=[pos[0],pos[1],pos[2]+10]
        for direction,offset in (("neg-y",(0,-32,0)),("neg-x",(-32,0,0)),
                                 ("pos-x",(32,0,0)),("pos-y",(0,32,0))):
            eye=[a+b for a,b in zip(center,offset)]
            call("camera_look_at",save_id=camera,pos=eye,target=center)
            png=call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                     frame=0,width=192,height=128,samples=1)
            images[(variant,direction)]=png
            if opts.sign_output:
                opts.sign_output.mkdir(parents=True,exist_ok=True)
                (opts.sign_output/f"{label}-{variant}-{direction}.png").write_bytes(png)
    for _,sid,_ in signs:
        call("set_timeline_flags",save_id=sid,hide=False)
    rows=[{"position":p[0],"faces":p[2]} for p in signs]
    saved=Path(call("project_action",action="save")["path"])
    assert source.read_bytes()==source_bytes
    assert call("project_action",action="open",path=str(saved))["loaded"]
    wait_ready(source.name)
    reopened=sign_states(json.loads(saved.read_bytes()))
    assert [{"position":p[0],"faces":p[2]} for p in reopened]==rows
    if history:
        assert [p[1] for p in reopened]==[p[1] for p in signs]
        for variant,(pos,sid,_) in enumerate(reopened):
            for _,other,_ in reopened:
                call("set_timeline_flags",save_id=other,hide=other!=sid)
            center=[pos[0],pos[1],pos[2]+10]
            for direction,offset in (("neg-y",(0,-32,0)),("neg-x",(-32,0,0)),
                                     ("pos-x",(32,0,0)),("pos-y",(0,32,0))):
                call("camera_look_at",save_id=camera,pos=[a+b for a,b in zip(center,offset)],target=center)
                assert call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                            frame=0,width=192,height=128,samples=1)==images[(variant,direction)]
        for _,sid,_ in reopened:
            call("set_timeline_flags",save_id=sid,hide=False)
        assert source.read_bytes()==source_bytes
        if opts.sign_output:
            opts.sign_output.mkdir(parents=True,exist_ok=True)
            (opts.sign_output/(label+".schem")).write_bytes(source_bytes)
            (opts.sign_output/(label+".miproject")).write_bytes(saved.read_bytes())
    return rows,images



def mixed_world(directory):
    world=directory/"mixed-world"
    region_dir=world/"region"
    region_dir.mkdir(parents=True)
    level=root(container("Data",number("version",19133),number("DataVersion",3700),
                         text("LevelName","Mixed sign QA"),number("SpawnX",15),
                         number("SpawnY",65),number("SpawnZ",0)))
    (world/"level.dat").write_bytes(gzip.compress(level,mtime=0))
    region=bytearray(8192)
    for chunk_x,version,modern,local_x in ((0,3700,False,15),(1,4325,True,0)):
        words=[0]*256
        words[0]=1 << (local_x*4)
        section=compound(number("Y",4,1),
            container("block_states",nlist("palette",10,[compound(text("Name","minecraft:air")),
                      compound(text("Name","minecraft:oak_sign"),container("Properties",text("rotation","0"),
                               text("waterlogged","false")))]),
                      tag(12,"data",be("i",256)+be("q"*256,*words))),
            container("biomes",nlist("palette",8,[string("minecraft:plains")])),
            array("SkyLight",bytes([255])*2048),array("BlockLight",bytes(2048)))
        entity=compound(text("id","minecraft:sign"),number("x",16*chunk_x+local_x),
                        number("y",64),number("z",0),
                        *(face_data(name,lines,modern,False) for name,lines in literal.items()),
                        number("is_waxed",0,1))
        data=root(number("DataVersion",version),number("xPos",chunk_x),number("zPos",0),
                  number("yPos",-4),text("Status","minecraft:full"),nlist("sections",10,[section]),
                  nlist("block_entities",10,[entity]))
        import zlib
        compressed=zlib.compress(data)
        record=be("I",len(compressed)+1)+bytes([2])+compressed
        count=(len(record)+4095)//4096
        sector=len(region)//4096
        region[chunk_x*4:chunk_x*4+4]=be("I",(sector<<8)|count)
        region.extend(record+bytes(count*4096-len(record)))
    (region_dir/"r.0.0.mca").write_bytes(region)
    return world


def exercise_mixed(directory):
    from mcp_world_export import read_nbt
    world=mixed_world(directory)
    before={p:p.read_bytes() for p in world.rglob("*") if p.is_file()}
    source=directory/"mixed.schem"
    call("project_action",action="new",name="mixed",folder=str(directory/"mixed"))
    result=call("export_world_schematic",world_path=str(world),dimension="overworld",
                start=[0,64,0],end=[32,65,1],output_path=str(source))
    assert result["saved"] and Path(result["path"])==source,result
    doc=read_nbt(gzip.decompress(source.read_bytes()))
    doc=doc.get("Schematic",doc)
    assert doc["DataVersion"]==4325,doc["DataVersion"]
    entities=doc["Blocks"]["BlockEntities"]
    assert len(entities)==2,entities
    assert {row['Pos'][0]:row['MineimatorDataVersion'] for row in entities}=={15:3700,16:4325},entities
    for row in entities:
        old=row['MineimatorDataVersion']==3700
        for side,lines in literal.items():
            assert row['Data'][side+'_text']['messages']==([json.dumps(v,separators=(',',':')) for v in lines] if old else lines),row
    assert all(p.read_bytes()==data for p,data in before.items())
    imported=call("import_asset_to_scene",path=str(source))
    assert imported["ok"] and imported["created_count"]>=1,imported
    wait_ready(source.name)
    call("set_playback",marker=0,playing=False)
    path=Path(call("project_action",action="save")["path"])
    signs=sign_states(json.loads(path.read_bytes()),spacing=16)
    rows=[{"position":p[0],"faces":p[2]} for p in signs]
    print("native mixed world sign text",json.dumps(rows),flush=True)
    assert call("project_action",action="open",path=str(path))["loaded"]
    wait_ready(source.name)
    assert [{"position":p[0],"faces":p[2]} for p in sign_states(json.loads(path.read_bytes()),spacing=16)]==rows
    assert all(p.read_bytes()==data for p,data in before.items())
    return rows



def translated(fallback,args,extra=None):
    value={"translate":"minions.qa.missing.translation","fallback":fallback,"with":args}
    if extra is not None:
        value["extra"]=extra
    return value


def exercise_translate(directory):
    target={
        "front":[{"text":"control front"},
                 translated("Owner: %s %%",[{"text":"Alice"}]),
                 translated("Pair %2$s / %1$s",[{"text":"A"},{"text":"B"}]),
                 {"text":"literal %s"}],
        "back":[{"text":"control back"},
                translated("Door: %s",[{"text":"North","extra":[{"text":"!"}]}]),
                translated("Items %s + %s",[{"text":"red"},{"text":"blue"}],[{"text":"."}]),
                {"text":"literal %1$s"}],
    }
    wanted={"front":"control front\nOwner: Alice %\nPair B / A\nliteral %s",
            "back":"control back\nDoor: North!\nItems red + blue.\nliteral %1$s"}
    old={"front":"control front\nOwner: %s %%\nPair %2$s / %1$s\nliteral %s",
         "back":"control back\nDoor: %s\nItems %s + %s.\nliteral %1$s"}
    reference={key:[{"text":line} for line in value.split("\n")] for key,value in wanted.items()}
    guard={
        "front":[{"text":"control front"},
                 translated("Broken %d",[{"text":"Alice"}]),
                 translated("Missing %2$s",[{"text":"A"}]),
                 translated("100%%",[])],
        "back":[{"text":"control back"},
                translated("Dynamic %s",[{"selector":"@p"}]),
                translated("Zero %0$s",[{"text":"A"}]),
                translated("Trailing %",[])],
    }
    guarded={"front":"control front\nBroken %d\nMissing %2$s\n100%",
             "back":"control back\nDynamic %s\nZero %0$s\nTrailing %"}
    guard_reference={key:[{"text":line} for line in value.split("\n")] for key,value in guarded.items()}
    all_exact=True
    previous={}
    previous_guard=None
    for modern in (False,True):
        version="modern" if modern else "legacy"
        control,control_images=exercise(directory,modern,"translate-reference-"+version,cases=((0,reference,True),(8,styled,True)),history=True)
        actual,actual_images=exercise(directory,modern,"translate-actual-"+version,cases=((0,target,True),(8,styled,True)),history=True)
        assert control[0]["faces"]==wanted and control[1]==actual[1] and control[1]["faces"]==expected[1],(control,actual)
        assert control[0]["position"]==actual[0]["position"],(control,actual)
        assert all(control_images[(1,d)]==actual_images[(1,d)] for d in ("neg-y","neg-x","pos-x","pos-y"))
        if previous:
            assert previous["control"]==control and previous["actual"]==actual
            assert previous["control_images"]==control_images and previous["actual_images"]==actual_images
        previous=dict(control=control,actual=actual,control_images=control_images,actual_images=actual_images)
        text_exact=actual[0]["faces"]==wanted
        image_exact=all(control_images[(0,d)]==actual_images[(0,d)] for d in ("neg-y","neg-x","pos-x","pos-y"))
        assert text_exact==image_exact,(text_exact,image_exact)
        if not text_exact:
            assert actual[0]["faces"]==old,(actual,old)
            delta=sum(control_images[(0,d)]!=actual_images[(0,d)] for d in ("neg-y","neg-x","pos-x","pos-y"))
            assert delta>=2,delta
        else:
            delta=0
        print(f"SIGN_TRANSLATE case={version} text={int(text_exact)} pixels={int(image_exact)} changed_views={delta} positive=1 geometry=1 reopen=1",flush=True)
        if opts.sign_output:
            (opts.sign_output/f"translate-{version}.json").write_text(json.dumps({"control":control,"actual":actual,
                "control_png":{str(k):hashlib.sha256(v).hexdigest() for k,v in control_images.items()},
                "actual_png":{str(k):hashlib.sha256(v).hexdigest() for k,v in actual_images.items()}},indent=2),encoding="utf-8")
        all_exact &= text_exact and image_exact
        guard_control,guard_control_images=exercise(directory,modern,"translate-guard-reference-"+version,cases=((0,guard_reference,True),(8,styled,True)),history=True)
        guard_actual,guard_actual_images=exercise(directory,modern,"translate-guard-actual-"+version,cases=((0,guard,True),(8,styled,True)),history=True)
        assert guard_control==guard_actual and guard_actual[0]["faces"]==guarded,(guard_control,guard_actual)
        assert guard_control_images==guard_actual_images
        if previous_guard is not None:
            assert previous_guard==(guard_actual,guard_actual_images)
        previous_guard=(guard_actual,guard_actual_images)
        print(f"SIGN_TRANSLATE_GUARD case={version} malformed=1 missing=1 dynamic=1 escaped=1 pixels=1",flush=True)
    print(f"SIGN_TRANSLATE_RESULT exact={int(all_exact)}",flush=True)
    assert all_exact,"native sign fallback lost static translation arguments"


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-sign-components-") as tmp:
    directory=Path(tmp)
    legacy,legacy_images=exercise(directory,False)
    modern,modern_images=exercise(directory,True)
    mixed=exercise_mixed(directory)
    boundary,boundary_images=exercise(directory,True,"snapshot-25w02a",4298)
    unknown,unknown_images=exercise(directory,False,"unknown",include_version=False)
    review={"legacy":legacy,"modern":modern,"mixed":mixed,"boundary":boundary,"unknown":unknown,
            "legacy_png":{f"{i}-{s}":hashlib.sha256(v).hexdigest() for (i,s),v in legacy_images.items()},
            "modern_png":{f"{i}-{s}":hashlib.sha256(v).hexdigest() for (i,s),v in modern_images.items()},
            "boundary_png":{f"{i}-{s}":hashlib.sha256(v).hexdigest() for (i,s),v in boundary_images.items()},
            "unknown_png":{f"{i}-{s}":hashlib.sha256(v).hexdigest() for (i,s),v in unknown_images.items()}}
    print("native sign component review",json.dumps(review),flush=True)
    if opts.sign_output:
        (opts.sign_output/"review.json").write_text(json.dumps(review,indent=2),encoding="utf-8")
    assert {i:row["faces"] for i,row in enumerate(legacy)}==expected,review
    assert modern[1]==legacy[1],review
    assert all(modern_images[(1,d)]==legacy_images[(1,d)] for d in ("neg-y","neg-x","pos-x","pos-y")),review
    assert all(row['faces']==expected[0] for row in mixed),review
    assert modern==legacy,review
    assert modern_images==legacy_images,review
    assert boundary==legacy and boundary_images==legacy_images,review
    assert unknown==legacy and unknown_images==legacy_images,review
    print("native versioned sign literal and structured component text preserves both rendered sides",flush=True)
    if opts.translate_fallback:
        exercise_translate(directory)
