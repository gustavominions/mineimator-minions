import argparse
import gzip
import json
from pathlib import Path
import time
import urllib.request
from mcp_world_export import root as nbt_root, container, number, tag, be, array, nlist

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
assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="shuffle-native",folder=str(root/"project"))
w,h,d=64,32,32
indices=bytes(0 if (x+y+z)%2 else 1+(x//8+y//8+z//8)%3 for y in range(h) for z in range(d) for x in range(w))
assert len(indices)==w*h*d and sum(v!=0 for v in indices)==32768
nbt=nbt_root(container("Schematic",number("Version",3),number("DataVersion",3700),
    number("Width",w,2),number("Height",h,2),number("Length",d,2),
    tag(11,"Offset",be("iiii",3,0,0,0)),container("Blocks",
        container("Palette",number("minecraft:air",0),number("minecraft:stone",1),
            number("minecraft:gold_block",2),number("minecraft:grass_block",3)),
        array("Data",indices),nlist("BlockEntities",10)),nlist("Entities",10)))
schem=root/"shuffle.schem"
schem.write_bytes(gzip.compress(nbt,mtime=0))
loaded=call("import_asset_to_scene",path=str(schem))
assert loaded["ok"] and loaded["created_count"]>=1,loaded
deadline=time.monotonic()+180
while time.monotonic()<deadline:
    rows=[r for r in call("list_resources")["resources"] if r["filename"]==schem.name]
    if len(rows)==1 and rows[0]["ready"]: break
    time.sleep(.25)
else: raise AssertionError(("native mesh resource not ready",rows))
camera=call("create_object",type="camera",name="shuffle camera")["save_id"]
call("camera_look_at",save_id=camera,pos=[-750,-1450,1250],target=[512,256,256])
call("set_environment",sky_clouds_show=False,ground_show=False,fog_show=False,sunlight_strength=1)
call("set_playback",marker=0,playing=False)
saved=Path(call("project_action",action="save")["path"])
assert saved.resolve()==(root/"project/shuffle-native.miproject").resolve()
doc=json.loads(saved.read_bytes())
assert len([r for r in doc["resources"] if r["filename"]==schem.name])==1
print("native mesh shuffle 65536 voxel schematic fixture authored",flush=True)
