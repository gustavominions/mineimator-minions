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

parser = argparse.ArgumentParser(description="native work camera roundtrip")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "work-camera-project"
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


def diff(a,b,path=""):
    if type(a) is not type(b):
        return [[path,type(a).__name__,type(b).__name__]]
    if isinstance(a,dict):
        out=[]
        for key in sorted(a.keys() | b.keys()):
            if key not in a or key not in b:
                out.append([path+"/"+key,a.get(key,"<missing>"),b.get(key,"<missing>")])
            else:
                out.extend(diff(a[key],b[key],path+"/"+key))
        return out
    if isinstance(a,list):
        if len(a)!=len(b):
            return [[path+"/length",len(a),len(b)]]
        return [row for i,(x,y) in enumerate(zip(a,b)) for row in diff(x,y,path+"/"+str(i))]
    return [[path,a,b]] if a!=b else []

call("project_action", action="new", name="work-camera", folder=str(folder))
ready()
call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, wind=False,
     sunlight_strength=0, sunlight_color="#000000", ambient_color="#ffffff", sky_color="#303030")
camera=obj("camera","scene camera",CAM_FOV=45)
call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,20,24],frame=0)
cube=obj("cube","ordinary cube",POS_X=-23,POS_Y=-30,POS_Z=20,RGB_MUL="#2040e0")
call("set_playback", marker=0, playing=False)
call("select_timelines",save_ids=[])
assert call("get_app_state")["selected_save_ids"]==[]
reference=render(camera,"standard","reference")[0]
reset_path,reset_bytes=save()
base=json.loads(reset_bytes)
work=base["project"]["work_camera"]
cases=[
    ("artifact",{"focus":[-23,20,-30],"angle_xy":312.93228,"angle_z":1.96869,"angle_look_xy":315,"angle_look_z":-5,"roll":0,"zoom":137.26646}),
    ("same-focus-boundary",{"focus":[0,6,0],"angle_xy":312.93228,"angle_z":1.96869,"angle_look_xy":315,"angle_look_z":-5,"roll":0,"zoom":137.26646}),
    ("translated",{**work,"focus":[1000,2000,-3000],"angle_xy":312.93228,"angle_z":1.96869,"angle_look_xy":315,"angle_look_z":-5,"roll":0,"zoom":137.26646}),
    ("roll",{**work,"focus":[-300,24,90],"angle_xy":123.45678,"angle_z":-12.34567,"angle_look_xy":12.34567,"angle_look_z":8.76543,"roll":11.23456,"zoom":81.23456}),
]
records=[]
for label,authored in cases:
    doc=json.loads(reset_bytes)
    doc["project"]["work_camera"]=authored
    path=folder/(label+".miproject")
    path.write_text(json.dumps(doc),encoding="utf-8")
    source=path.read_bytes()
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready(path)
    assert path.read_bytes()==source
    assert call("get_app_state")["selected_save_ids"]==[]
    assert render(camera,"standard",label+"-before-save")[0]==reference
    canonical,after=save()
    assert canonical==path
    actual=json.loads(after)
    delta=diff(doc,actual)
    (root/(label+"-authored.json")).write_bytes(source)
    (root/(label+"-loaded.json")).write_bytes(after)
    assert all(row[0].startswith("/project/work_camera/") for row in delta), (label,delta)
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready(path)
    assert render(camera,"standard",label+"-reopen")[0]==reference
    _,second=save()
    second_delta=diff(actual,json.loads(second))
    (root/(label+"-reopened.json")).write_bytes(second)
    assert all(row[0].startswith("/project/work_camera/") for row in second_delta),(label,second_delta)
    record={"case":label,"authored":authored,"actual":actual["project"]["work_camera"],
            "first_delta":delta,"second_delta":second_delta,
            "raw_stable_second":second==after,"scene_png_exact":True}
    records.append(record)
    print("WORK_CAMERA_ROUNDTRIP",json.dumps(record,sort_keys=True),flush=True)
assert reset_path.read_bytes()==reset_bytes
(root/"work-camera-report.json").write_text(json.dumps(records,indent=2),encoding="utf-8")
print("native work camera roundtrip scene and source controls passed",flush=True)
assert not any(row["first_delta"] or row["second_delta"] or not row["raw_stable_second"] for row in records),records
print("native work camera authored values and canonical repeated save exact",flush=True)
