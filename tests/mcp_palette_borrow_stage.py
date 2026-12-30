import argparse
import copy
import gzip
import json
from pathlib import Path
import time
import urllib.request
from zipfile import ZipFile
from mcp_world_export import schematic_bytes
import struct
import zlib

def texture(blue):
    def chunk(kind,data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data))
    pixels=b"".join(b"\0"+b"".join(bytes((x*16,y*16,blue,255)) for x in range(16)) for y in range(16))
    return b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",16,16,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(pixels))+chunk(b"IEND",b"")

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--fixture-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.fixture_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
rid=0
def call(name,/,**args):
    global rid
    rid+=1
    req=urllib.request.Request(f"http://127.0.0.1:{opts.disposable_editor}/mcp",
        json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}}).encode(),
        {"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=120) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    return json.loads(result["content"][0]["text"])
def wait_resource(filename):
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        rows=[r for r in call("list_resources")["resources"] if r["filename"]==filename]
        if rows and all(r["ready"] for r in rows): return rows[0]["save_id"]
        time.sleep(.25)
    raise AssertionError(("native palette resource not ready",filename,rows))
assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="palette-native",folder=str(root/"project"))
camera=call("create_object",type="camera",name="palette camera")["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-730,470],target=[0,300,35])
call("add_keyframe",save_id=camera,frame=10,values={"POS_X":25})
schem=root/"palette.schem"
schem.write_bytes(gzip.compress(schematic_bytes(),mtime=0))
loaded=call("import_asset_to_scene",path=str(schem))
assert loaded["ok"] and loaded["created_count"]>=1,loaded
wait_resource(schem.name)
pack=root/"palette-fixture.zip"
with ZipFile(pack,"w") as out:
    out.writestr("pack.mcmeta",json.dumps({"pack":{"pack_format":5,"description":"palette fixture"}}))
    out.writestr("assets/minecraft/textures/block/stone.png",texture(231))
resource=call("import_asset",path=str(pack),type="pack")
packid=wait_resource(resource["filename"])
kinds=("stone","grass_block","oak_leaves","water","redstone_block","gold_block","sand","oak_log")
ids=[]
for i,kind in enumerate(kinds):
    ids.append(call("create_object",type="block",block_name=kind,name=f"palette block {i}",
                    values={"POS_X":i*20,"POS_Z":20})["save_id"])
call("set_environment",sky_clouds_show=True,ground_show=False,fog_show=False,sky_time=40)
call("set_playback",marker=0,playing=False)
saved=Path(call("project_action",action="save")["path"])
doc=json.loads(saved.read_bytes())
templates=[next(t for t in doc["timelines"] if t["id"]==sid) for sid in ids]
assert len(templates)==8 and len({t["block"]["name"] for t in templates})==8,templates
rows=[t for t in doc["timelines"] if t["id"] not in ids]
used={t["id"] for t in rows}
for i in range(512):
    row=copy.deepcopy(templates[i%8])
    sid=ids[i] if i<8 else f"PAL{i:013d}"
    assert sid not in used
    used.add(sid)
    row["id"]=sid
    row["name"]=f"palette block {i}"
    if i%3==0: row["block"]["tex"]=packid
    keys=row.setdefault("keyframes",{})
    first=keys.setdefault("0",{})
    assert isinstance(first,dict),row
    first.update(POS_X=(i%32-15.5)*20,POS_Y=(i//32)*20+280,POS_Z=(i%5)*8+10,TRANSITION="linear")
    second=copy.deepcopy(first)
    second["POS_Z"]+=4+i%3
    keys["10"]=second
    rows.append(row)
doc["timelines"]=rows
saved.write_text(json.dumps(doc),encoding="utf-8")
assert call("project_action",action="open",path=str(saved))["loaded"]
wait_resource(schem.name)
assert wait_resource(resource["filename"])==packid
assert call("project_action",action="save")["saved"]
saved_doc=json.loads(saved.read_bytes())
blocks=[r for r in saved_doc["timelines"] if r.get("name","").startswith("palette block ")]
assert len(blocks)==512 and len({r["id"] for r in blocks})==512
assert len({r["block"]["name"] for r in blocks})==8
assert any(r["block"]["tex"]==packid for r in blocks)
print("native palette 512 blocks, two packs and schematic fixture authored",flush=True)
