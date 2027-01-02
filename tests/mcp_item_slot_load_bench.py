import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import time
import struct
import zlib
import urllib.request

parser = argparse.ArgumentParser(description="native item slot load benchmark")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "item-slot-load-project"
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
modes = ("standard", "realistic")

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



def render(camera, mode, label):
    result = call("render_camera_frame", raw=True, camera_save_id=camera, frame=0,
                  renderer=mode, width=width, height=height, samples=2)
    png = base64.b64decode(result["content"][1]["data"], validate=True)
    (root / f"{mode}-{label}.png").write_bytes(png)
    return png, decode(png)


def save():
    result = call("project_action", action="save")
    assert result["saved"], result
    path = Path(result["path"]).resolve()
    assert path.is_file() and path.is_relative_to(folder), path
    return path, path.read_bytes()


def render_at(camera,f,label):
    result=call("render_camera_frame",raw=True,camera_save_id=camera,frame=f,
                renderer="standard",width=width,height=height,samples=2)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    (root/f"{label}.png").write_bytes(png)
    return png

call("project_action",action="new",name="item-slot-load",folder=str(folder))
ready()
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#ffffff",sky_color="#303030")
camera=obj("camera","camera",CAM_FOV=45)
call("camera_look_at",save_id=camera,pos=[0,-120,24],target=[0,20,24],frame=0)
items=[obj("item",f"item {i}",POS_X=x,POS_Y=20,POS_Z=24) for i,x in enumerate((-24,-8,8,24))]
for i,sid in enumerate(items):
    call("set_keyframes",save_id=sid,keyframes=[{"frame":0,"values":{"POS_X":-24+16*i}},
        {"frame":4,"values":{"POS_Z":25}}])
call("set_playback",marker=0,playing=False)
call("select_timelines",save_ids=[])
base_path,base_bytes=save()
base=json.loads(base_bytes)
names=["item/apple","item/diamond_sword","item/netherite_sword","item/iron_ingot",
       "item/golden_apple","item/this_item_does_not_exist","",123,False]
def make_source(count):
    doc=json.loads(base_bytes)
    for j,sid in enumerate(items):
        row=next(r for r in doc["timelines"] if r["id"]==sid)
        assert row["animated"] and row["keyframes"],row
        template=dict(next(iter(row["keyframes"].values())))
        row["keyframes"]={}
        for f in range(count):
            val=dict(template)
            val["ITEM_NAME"]=names[(f+j)%len(names)]
            val["POS_X"]=-24+16*j
            val["POS_Z"]=24+(f%3)
            row["keyframes"][str(f)]=val
    return json.dumps(doc,separators=(",",":"),sort_keys=True).encode()
reports=[]
for label,count in (("small",4),("large",1024)):
    source=make_source(count)
    canonical=None
    hashes=None
    timings=[]
    for i,mode in enumerate(("legacy","indexed","indexed","legacy","indexed","legacy","legacy","indexed")):
        path=folder/f"slot-{mode}-{label}-{i}.miproject"
        path.write_bytes(source)
        start=time.perf_counter_ns()
        assert call("project_action",action="open",path=str(path))["loaded"]
        ready(path)
        elapsed=time.perf_counter_ns()-start
        assert path.read_bytes()==source
        images=[render_at(camera,f,f"{label}-{i}-frame-{f}") for f in (0,min(count-1,4))]
        path2,after=save()
        assert path2==path
        current=[hashlib.sha256(x).hexdigest() for x in images]
        if canonical is None:
            canonical=after
            hashes=current
            actual=json.loads(after)
            valid=set()
            for sid in items:
                row=next(r for r in actual["timelines"] if r["id"]==sid)
                assert len(row["keyframes"])==count
                for value in row["keyframes"].values():
                    if "ITEM_NAME" in value:
                        valid.add(value["ITEM_NAME"])
            assert len(valid)>=3,(label,valid)
        else:
            assert after==canonical,(label,i,mode,"canonical document mismatch")
            assert current==hashes,(label,i,mode,"render mismatch")
        timings.append({"mode":mode,"full_ns":elapsed})
        print("ITEM_SLOT_BENCH_LOAD",json.dumps({"case":label,"mode":mode,"index":i,
                "keys":count*len(items),"source_bytes":len(source),"canonical_bytes":len(after),
                "full_ns":elapsed,"sha256":hashlib.sha256(after).hexdigest(),"png":current},sort_keys=True),flush=True)
    reports.append({"case":label,"keys":count*len(items),"timings":timings})
assert base_path.read_bytes()==base_bytes
(root/"report.json").write_text(json.dumps(reports,indent=2),encoding="utf-8")
print("native item keyframe load indexed and legacy documents and renders exact",flush=True)
