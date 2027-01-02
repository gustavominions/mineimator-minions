import argparse
import base64
import json
from pathlib import Path
import time
import struct
import zlib
import zipfile
import urllib.request

parser = argparse.ArgumentParser(description="native item atlas isolation")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "item-atlas-project"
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

def decode(data):
    assert data.startswith(bytes.fromhex("89504e470d0a1a0a"))
    pos = 8
    payload = bytearray()
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos+8])
        chunk = data[pos+8:pos+8+n]
        assert zlib.crc32(kind+chunk) & 0xffffffff == int.from_bytes(data[pos+8+n:pos+12+n], "big")
        pos += n+12
        if kind == b"IHDR":
            w,h,depth,color,compression,filtering,interlace = struct.unpack(">IIBBBBB",chunk)
            assert (w,h,depth,compression,filtering,interlace) == (width,height,8,0,0,0) and color in (2,6)
        elif kind == b"IDAT":
            payload.extend(chunk)
        elif kind == b"IEND":
            break
    c = 4 if color == 6 else 3
    stride = width*c
    raw = zlib.decompress(payload)
    assert len(raw) == height*(stride+1)
    prev = bytearray(stride)
    rgb = bytearray()
    for y in range(height):
        method = raw[y*(stride+1)]
        assert method <= 4
        row = bytearray(raw[y*(stride+1)+1:(y+1)*(stride+1)])
        for x in range(stride):
            if method == 0:
                break
            a = row[x-c] if x>=c else 0
            b = prev[x]
            d = prev[x-c] if x>=c else 0
            if method == 1:
                value = a
            elif method == 2:
                value = b
            elif method == 3:
                value = (a+b)//2
            else:
                p = a+b-d
                pa,pb,pd = abs(p-a),abs(p-b),abs(p-d)
                value = a if pa<=pb and pa<=pd else b if pb<=pd else d
            row[x] = (row[x]+value)&255
        if c == 4:
            assert all(x==255 for x in row[3::4]), ("nonopaque beauty",y)
            for x in range(0,stride,4):
                rgb.extend(row[x:x+3])
        else:
            rgb.extend(row)
        prev = row
    assert len(rgb) == width*height*3
    return rgb



def save():
    result = call("project_action", action="save")
    assert result["saved"], result
    path = Path(result["path"]).resolve()
    assert path.is_file() and path.is_relative_to(folder), path
    return path, path.read_bytes()


def png_chunk(kind,data):
    return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
def texture(w,h,color,center=False):
    pixels=b"".join(b"\0"+b"".join(bytes(color if (not center or 5<=x<11 and 5<=y<11) else (0,0,0,0))
                                       for x in range(w)) for y in range(h))
    return b"\x89PNG\r\n\x1a\n"+png_chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,6,0,0,0))+png_chunk(b"IDAT",zlib.compress(pixels))+png_chunk(b"IEND",b"")
def render_at(camera,frame,label):
    result=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
                renderer="standard",width=width,height=height,samples=2)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    (root/f"{label}.png").write_bytes(png)
    return png,decode(png)
def count(rgb,channel):
    return sum(rgb[i+channel]>rgb[i+(channel+1)%3]+30 and
               rgb[i+channel]>rgb[i+(channel+2)%3]+30 for i in range(0,len(rgb),3))
call("project_action",action="new",name="item-atlas",folder=str(folder))
ready()
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#ffffff",sky_color="#303030")
camera=obj("camera","camera",CAM_FOV=45)
call("camera_look_at",save_id=camera,pos=[0,-80,16],target=[0,0,16],frame=0)
item=obj("item","atlas probe",POS_X=0,POS_Y=0,POS_Z=16,SCA_X=2,SCA_Z=2)
call("set_keyframes",save_id=item,keyframes=[{"frame":0,"values":{"POS_X":0}},
     {"frame":1,"values":{"POS_X":1}}])
call("set_playback",marker=0,playing=False)
call("select_timelines",save_ids=[])
seed,seed_bytes=save()
doc=json.loads(seed_bytes)
item_row=next(x for x in doc["timelines"] if x["id"]==item)
key=dict(next(iter(item_row["keyframes"].values())))
item_row["keyframes"]={str(i):dict(key,ITEM_NAME="",ITEM_SLOT=i,CUSTOM_ITEM_SLOT=True,POS_X=0) for i in range(161)}
inventory_path=folder/"inventory.miproject"
inventory_path.write_text(json.dumps(doc),encoding="utf-8")
assert call("project_action",action="open",path=str(inventory_path))["loaded"]
ready(inventory_path)
call("select_timelines",save_ids=[])
_,inventory_bytes=save()
keys=next(x for x in json.loads(inventory_bytes)["timelines"] if x["id"]==item)["keyframes"]
assert len(keys)==161
inventory={int(k):v.get("ITEM_NAME","") for k,v in keys.items()}
missing=[i for i in range(161) if "ITEM_SLOT" not in keys[str(i)]]
assert len(missing)<=1,missing
default=missing[0] if missing else 0
assert all(int(keys[str(i)].get("ITEM_SLOT",default))==i for i in range(161))
assert all(keys[str(i)].get("CUSTOM_ITEM_SLOT",False) for i in range(161))
first={}
for i in sorted(inventory):
    name=inventory[i]
    if name: first.setdefault(name,i)
valid=lambda i: first.get(inventory.get(i))==i and isinstance(inventory.get(i),str) and inventory[i].startswith("item/") and len(inventory[i])>5
offsets=(16,32,48,64,96,128)
donor=None
for i in range(1,10):
    if not valid(i):continue
    targets=[i+d for d in offsets if valid(i+d) and inventory[i+d]!=inventory[i]]
    names=[inventory[t] for t in targets]
    if i+32 in targets and len(targets)>=4 and len(set(names))==len(names):
        donor=i
        break
assert donor is not None,inventory
print("ITEM_ATLAS_INVENTORY",json.dumps({"donor":[donor,inventory[donor]],"targets":[[i,inventory[i]] for i in targets]},sort_keys=True),flush=True)
native_donor=render_at(camera,donor,"native-donor")[0]
native_target=render_at(camera,targets[0],"native-target")[0]
assert native_donor!=native_target,"native authored custom item slots not visibly distinct"
pack_paths={}
pack_ids={}
for variant,h in (("square",16),("tall",64)):
    pack=root/f"atlas-{variant}.zip"
    with zipfile.ZipFile(pack,"w",compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta",json.dumps({"pack":{"pack_format":5,"description":"atlas isolation fixture"}}))
        archive.writestr("assets/minecraft/textures/"+inventory[donor]+".png",texture(16,h,(240,10,15,255)))
        for t in targets:
            archive.writestr("assets/minecraft/textures/"+inventory[t]+".png",texture(16,16,(10,240,15,255),center=True))
    imported=call("import_asset",path=str(pack),type="pack")
    sid=imported["save_id"]
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        if app["assets_ready"] and not app["window_state"] and any(r["save_id"]==sid and r["ready"] for r in resources):
            break
        time.sleep(.2)
    else:raise AssertionError(("pack not ready",variant,resources))
    pack_paths[variant]=(pack,pack.read_bytes(),imported["filename"])
    pack_ids[variant]=sid
_,imported_source=save()
images={}
for variant in ("square","tall"):
    doc=json.loads(imported_source)
    row=next(x for x in doc["timelines"] if x["id"]==item)
    template=next(x for x in doc["templates"] if x["id"]==row["temp"])
    template["item"]["tex"]=pack_ids[variant]
    template["item"]["3d"]=False
    template["item"]["face_camera"]=True
    template["item"]["bounce"]=False
    template["item"]["spin"]=False
    path=folder/f"atlas-{variant}.miproject"
    path.write_text(json.dumps(doc),encoding="utf-8")
    source=path.read_bytes()
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready(path)
    deadline=time.monotonic()+120
    observed=None
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        matches={v:[r for r in resources if r["save_id"]==pack_ids[v] and r["filename"]==pack_paths[v][2]] for v in pack_ids}
        state={v:[(r["save_id"],r["filename"],r["ready"]) for r in rows] for v,rows in matches.items()}
        if state!=observed:
            print("ITEM_ATLAS_PACK_READY",json.dumps({"project":variant,"resources":state},sort_keys=True),flush=True)
            observed=state
        if (app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve()==path
            and all(len(rows)==1 and rows[0]["ready"] for rows in matches.values())):
            break
        time.sleep(.1)
    else:
        raise AssertionError(("reopened native resources did not become ready",variant,observed))
    frames={}
    for slot in [donor]+targets:
        frames[slot]=render_at(camera,slot,f"{variant}-{slot}")
    for slot in [donor]+targets:
        assert render_at(camera,slot,f"{variant}-repeat-{slot}")[0]==frames[slot][0],("native ready pack changed after render",variant,slot)
    assert path.read_bytes()==source
    _,saved=save()
    saved_doc=json.loads(saved)
    item_saved=next(x for x in saved_doc["timelines"] if x["id"]==item)
    template_saved=next(x for x in saved_doc["templates"] if x["id"]==item_saved["temp"])
    assert template_saved["item"]["tex"]==pack_ids[variant]
    images[variant]=frames
assert seed.read_bytes()==seed_bytes
for variant,(pack,raw,filename) in pack_paths.items():
    assert pack.read_bytes()==raw and (folder/filename).read_bytes()==raw
donor_counts={v:count(images[v][donor][1],0) for v in images}
print("ITEM_ATLAS_DONOR",json.dumps(donor_counts),flush=True)
assert all(n>=30 for n in donor_counts.values()),("donor was not visibly red",donor_counts)
assert images["square"][donor][0]==images["tall"][donor][0],"first-cell donor changed"
reports=[]
for slot in targets:
    square=images["square"][slot]
    tall=images["tall"][slot]
    green=count(square[1],1)
    red=count(square[1],0)
    assert green>=5 and red==0,(slot,green,red)
    rec={"slot":slot,"name":inventory[slot],"control_green":green,"control_red":red,
         "tall_green":count(tall[1],1),"tall_red":count(tall[1],0),
         "target_png_exact":square[0]==tall[0]}
    print("ITEM_ATLAS_ISOLATION",json.dumps(rec,sort_keys=True),flush=True)
    reports.append(rec)
(root/"report.json").write_text(json.dumps(reports,indent=2),encoding="utf-8")
print("native donor and target sprite positive controls passed",flush=True)
assert all(x["tall_red"]==0 and x["target_png_exact"] for x in reports),reports
print("native non-square item texture does not contaminate unrelated atlas slots",flush=True)
