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
parser.add_argument("--structure-output", type=Path)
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



def structure(mode):
    modern=mode in ("modern","compact","mixed")
    prop=lambda facing:container("properties" if modern else "Properties",
        text("facing",facing),text("waterlogged","false"),text("cracked","false"))
    key="id" if modern else "Name"
    def state(facing=None):
        return compound(text(key,"minecraft:decorated_pot"),*((prop(facing),) if facing else ()))
    if mode=="compact":
        palette=nlist("palette",8,[string("minecraft:decorated_pot")])
        indices=(0,0)
    elif mode=="mixed":
        palette=nlist("palette",10,[compound(text("","minecraft:decorated_pot")),state("east")])
        indices=(0,1)
    elif mode=="legacy_default":
        palette=nlist("palette",10,[state()])
        indices=(0,0)
    elif mode=="legacy_mixed":
        palette=nlist("palette",10,[state(),state("east")])
        indices=(0,1)
    else:
        palette=nlist("palette",10,[state("north"),state("east")])
        indices=(0,1)
    decorations=dict(zip(("front","left","right","back"),("angler","archer","arms_up","blade")))
    if modern:
        sherds=container("sherds",*(container(side,text("id","minecraft:"+name+"_pottery_sherd"),number("count",1))
                                    for side,name in decorations.items()))
    else:
        sherds=nlist("sherds",8,[string("minecraft:"+name+"_pottery_sherd") for name in decorations.values()])
    blocks=[compound(number("state",idx),nlist("pos",3,[be("i",x),be("i",0),be("i",0)]),
                     container("nbt",text("id","minecraft:decorated_pot"),sherds))
            for x,idx in zip((0,8),indices)]
    return root(number("DataVersion",5009 if modern else 3700),
                nlist("size",3,[be("i",9),be("i",1),be("i",1)]),
                palette,nlist("blocks",10,blocks),nlist("entities",10))


def wait_ready(filename):
    deadline=time.monotonic()+60
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        matches=[r for r in resources if Path(r["filename"]).name==filename]
        if app["assets_ready"] and not app["window_state"] and len(matches)==1 and matches[0]["ready"]:
            return
        time.sleep(.25)
    raise AssertionError(("structure scenery did not become ready",filename,resources,app))


def rows(document):
    result=[]
    templates={t["id"]:t for t in document["templates"]}
    for row in document["timelines"]:
        if row.get("block_build_name")!="decorated_pot":
            continue
        assert row["type"]=="special_block",row
        model=row.get("model") or templates[row["temp"]]["model"]
        live=call("get_timeline",save_id=row["id"])
        result.append({"save_id":row["id"],"position":live["world_pos"],
                       "build_state":row["block_build_state"],"model":model,
                       "rotation":row["default_values"].get("ROT_Z",0)})
    return sorted(result,key=lambda r:-r["position"][1])


def semantic(items):
    return [{k:v for k,v in row.items() if k!="save_id"} for row in items]


def exercise(directory,mode,reference=None):
    source=directory/(mode+".nbt")
    source.write_bytes(gzip.compress(structure(mode),mtime=0))
    source_bytes=source.read_bytes()
    call("project_action",action="new",name=mode,folder=str(directory/mode))
    assert call("get_app_state")["assets_ready"]
    imported=call("import_asset_to_scene",path=str(source))
    assert imported["ok"],imported
    wait_ready(source.name)
    call("set_playback",marker=0,playing=False)
    call("set_environment",sunlight_strength=0,ambient_color="#FFFFFF",sky_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False)
    path=Path(call("project_action",action="save")["path"])
    document=json.loads(path.read_bytes())
    items=rows(document)
    state=semantic(items)
    print("native structure state",mode,json.dumps(state),flush=True)
    if reference is None:
        assert len(items)==2,("expected two native pot models",items,document["timelines"])
        positions=[r["position"] for r in items]
        assert positions[0][0]==positions[1][0] and positions[0][2]==positions[1][2],positions
        assert positions[0][1]-positions[1][1]==128,positions
    else:
        positions=[r["position"] for r in reference]
    camera=call("create_object",type="camera",name="structure camera")["save_id"]
    images={}
    for index,pos in enumerate(positions):
        for row in items:
            call("set_timeline_flags",save_id=row["save_id"],hide=row["position"]!=pos)
        center=[pos[0],pos[1],pos[2]+5]
        for direction,offset in (("neg-y",(0,-40,0)),("neg-x",(-40,0,0)),
                                 ("pos-x",(40,0,0)),("pos-y",(0,40,0))):
            eye=[a+b for a,b in zip(center,offset)]
            call("camera_look_at",save_id=camera,pos=eye,target=center)
            png=call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                     frame=0,width=192,height=128,samples=1)
            images[(index,direction)]=png
            if opts.structure_output:
                opts.structure_output.mkdir(parents=True,exist_ok=True)
                (opts.structure_output/f"{mode}-{index}-{direction}.png").write_bytes(png)
    for row in items:
        call("set_timeline_flags",save_id=row["save_id"],hide=False)
    assert source.read_bytes()==source_bytes
    saved=Path(call("project_action",action="save")["path"])
    assert call("project_action",action="open",path=str(saved))["loaded"]
    wait_ready(source.name)
    assert semantic(rows(json.loads(saved.read_bytes())))==state,(mode,state)
    if reference is None:
        empty_name=mode+"-empty"
        call("project_action",action="new",name=empty_name,folder=str(directory/empty_name))
        assert call("get_app_state")["assets_ready"]
        call("set_playback",marker=0,playing=False)
        call("set_environment",sunlight_strength=0,ambient_color="#FFFFFF",sky_color="#101010",
             ground_show=False,sky_clouds_show=False,fog_show=False)
        camera=call("create_object",type="camera",name="structure camera")["save_id"]
        pos=positions[1]
        center=[pos[0],pos[1],pos[2]+5]
        eye=[center[0],center[1]+40,center[2]]
        call("camera_look_at",save_id=camera,pos=eye,target=center)
        blank_path=Path(call("project_action",action="save")["path"])
        blank_doc=json.loads(blank_path.read_bytes())
        assert all(row["type"]=="camera" for row in blank_doc["timelines"]),blank_doc["timelines"]
        empty=call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                   frame=0,width=192,height=128,samples=1)
        print("native structure visibility",mode,hashlib.sha256(empty).hexdigest(),
              hashlib.sha256(images[(1,"pos-y")]).hexdigest(),flush=True)
        if opts.structure_output:
            (opts.structure_output/f"{mode}-empty.png").write_bytes(empty)
        assert empty!=images[(1,"pos-y")],("native reference pot must visibly render",mode)
    return state,images


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-structure-palette-") as tmp:
    directory=Path(tmp)
    old,old_images=exercise(directory,"legacy")
    default,default_images=exercise(directory,"legacy_default")
    compact,compact_images=exercise(directory,"compact",default)
    old_mixed,old_mixed_images=exercise(directory,"legacy_mixed")
    modern,modern_images=exercise(directory,"modern",old)
    mixed,mixed_images=exercise(directory,"mixed",old_mixed)
    cases={"legacy":(old,old_images),"legacy_default":(default,default_images),
           "compact":(compact,compact_images),"legacy_mixed":(old_mixed,old_mixed_images),
           "modern":(modern,modern_images),"mixed":(mixed,mixed_images)}
    review={name:{"rows":state,"png":{f"{i}-{d}":hashlib.sha256(v).hexdigest()
                      for (i,d),v in images.items()}} for name,(state,images) in cases.items()}
    print("native structure palette review",json.dumps(review),flush=True)
    if opts.structure_output:
        (opts.structure_output/"review.json").write_text(json.dumps(review,indent=2),encoding="utf-8")
    assert old[0]["build_state"]!=old[1]["build_state"],review
    assert (old[0]["rotation"]-old[1]["rotation"])%360 in (90,270),review
    assert compact==default and compact_images==default_images,review
    assert modern==old and modern_images==old_images,review
    assert mixed==old_mixed and mixed_images==old_mixed_images,review
print("native versioned structure palette preserves model state and rendered placement",flush=True)
