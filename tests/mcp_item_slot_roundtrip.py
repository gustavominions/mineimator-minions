import argparse
import base64
import json
from pathlib import Path
import time
import urllib.request

parser = argparse.ArgumentParser(description="native item slot load roundtrip")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "item-slot-roundtrip-project"
assert not folder.exists(), folder
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=120) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])


def ready(path=None):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        state = call("get_app_state")
        if (state["assets_ready"] and not state["window_state"]
                and Path(state["project_folder"]).resolve() == folder
                and (path is None or Path(state["project_file"]).resolve() == path)):
            return state
        time.sleep(0.1)
    raise AssertionError(("editor not ready", state))


def obj(kind, name, **values):
    args = {"values": values} if values else {}
    return call("create_object", type=kind, name=name, **args)["save_id"]


width, height = 240, 160

def save():
    result = call("project_action", action="save")
    assert result["saved"], result
    path = Path(result["path"]).resolve()
    assert path.is_file() and path.is_relative_to(folder), path
    return path, path.read_bytes()


def render_at(camera,frame,label):
    result=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
                renderer="standard",width=width,height=height,samples=2)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    (root/f"{label}.png").write_bytes(png)
    return png
def item_row(data,sid):
    return next(r for r in json.loads(data)["timelines"] if r["id"]==sid)
def native_open(path,data):
    path.write_bytes(data)
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready(path)
    assert path.read_bytes()==data
def dump(doc):
    return json.dumps(doc,separators=(",",":"),sort_keys=True).encode()

call("project_action",action="new",name="item-slot-roundtrip",folder=str(folder))
ready()
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#ffffff",sky_color="#303030")
camera=obj("camera","camera",CAM_FOV=45)
call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,20,24],frame=0)
item=obj("item","item",POS_X=0,POS_Y=20,POS_Z=24)
call("set_keyframes",save_id=item,keyframes=[{"frame":0,"values":{"POS_X":0}},
          {"frame":1,"values":{"POS_Z":25}}])
call("set_playback",marker=0,playing=False)
call("select_timelines",save_ids=[])
base_path,base_source=save()
doc=json.loads(base_source)
row=next(r for r in doc["timelines"] if r["id"]==item)
assert row["animated"] and row["keyframes"]
template=dict(next(iter(row["keyframes"].values())))
inventory_count=858
row["keyframes"]={str(i):dict(template,ITEM_NAME="",ITEM_SLOT=i,POS_X=0,POS_Z=24)
                  for i in range(inventory_count)}
inventory_path=folder/"inventory.miproject"
native_open(inventory_path,dump(doc))
_,inventory_source=save()
inventory=item_row(inventory_source,item)["keyframes"]
assert len(inventory)==inventory_count
missing=[i for i in range(inventory_count) if "ITEM_SLOT" not in inventory[str(i)]]
assert len(missing)<=1,missing
default=missing[0] if missing else item_row(inventory_source,item).get("default_values",{}).get("ITEM_SLOT",0)
actual_slot=lambda row:int(row.get("ITEM_SLOT",default))
names={i:inventory[str(i)].get("ITEM_NAME","") for i in range(inventory_count)}
assert all(actual_slot(inventory[str(i)])==i for i in range(inventory_count))
first={}
for i,n in names.items():
    if n: first.setdefault(n,i)
assert len(first)>=800 and "item/diamond_sword" in first
dup=[i for i,n in names.items() if n and first[n]!=i]
empty=[i for i,n in names.items() if not n]
assert len(dup)+len(empty)>0,(len(first),len(dup),len(empty))
print("NATIVE_ITEM_INVENTORY",json.dumps({"slots":inventory_count,"unique_nonempty":len(first),
      "duplicates":len(dup),"empty":len(empty),"default_slot":default},sort_keys=True),flush=True)
doc=json.loads(inventory_source)
row=next(r for r in doc["timelines"] if r["id"]==item)
keyframes=row["keyframes"]
probe=next(i for i,n in names.items() if n and n!="item/diamond_sword")
for j,(name,slot) in enumerate((("item/not_a_real_fixture_item",probe),("",probe),(123,probe),(False,probe),("",-1))):
    keyframes[str(inventory_count+j)]=dict(template,ITEM_NAME=name,ITEM_SLOT=slot,POS_X=0,POS_Z=24)
query_path=folder/"query.miproject"
native_open(query_path,dump(doc))
call("select_timelines",save_ids=[item])
frames=[first["item/diamond_sword"],probe,inventory_count,inventory_count+1]
if dup: frames.append(dup[0])
before={f:render_at(camera,f,f"before-{f}") for f in frames}
call("select_timelines",save_ids=[])
_,canonical=save()
actual=item_row(canonical,item)["keyframes"]
assert len(actual)==inventory_count+5
for i,name in names.items():
    expected=first[name] if name else i
    assert actual_slot(actual[str(i)])==expected,(i,name,actual[str(i)],expected)
    assert actual[str(i)].get("ITEM_NAME","")==name,(i,name,actual[str(i)])
fallback=first["item/diamond_sword"]
assert actual_slot(actual[str(inventory_count)])==fallback
assert actual_slot(actual[str(inventory_count+4)])==fallback
controls=[(j,actual_slot(actual[str(inventory_count+j)]),actual[str(inventory_count+j)].get("ITEM_NAME","")) for j in range(5)]
print("NATIVE_ITEM_CONTROLS",json.dumps({"actual":controls,"probe":probe,"fallback":fallback}),flush=True)
assert actual_slot(actual[str(inventory_count+1)])==probe
assert all(actual_slot(actual[str(inventory_count+j)])==fallback for j in (2,3)),controls
assert save()[1]==canonical
assert call("project_action",action="open",path=str(query_path))["loaded"]
ready(query_path)
assert all(render_at(camera,f,f"reopened-{f}")==before[f] for f in frames)
assert save()[1]==canonical
f=frames[0]
call("set_keyframes",save_id=item,keyframes=[{"frame":f,"values":{"POS_X":16}}])
edited=render_at(camera,f,"edited")
assert edited!=before[f]
call("history_action",action="undo")
assert render_at(camera,f,"undo")==before[f]
call("history_action",action="redo")
assert render_at(camera,f,"redo")==edited
call("history_action",action="undo")
assert render_at(camera,f,"restored")==before[f]
_,after=save()
assert item_row(after,item)["keyframes"]==actual
assert base_path.read_bytes()==base_source
(root/"report.json").write_text(json.dumps({"inventory":inventory_count,"unique":len(first),
    "duplicates":len(dup),"empty":len(empty),"missing_fallback":fallback,
    "canonical_bytes":len(canonical),"png_exact":True,"undo_redo_exact":True},indent=2),encoding="utf-8")
print("native item inventory first match, missing fallback, exact reopen and undo verified",flush=True)
