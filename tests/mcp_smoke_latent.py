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

parser = argparse.ArgumentParser(description="native disabled smoke persistence")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "latent-smoke-project"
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


call("project_action",action="new",name="latent-smoke",folder=str(folder))
ready()
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#ffffff",sky_color="#303030")
camera=obj("camera","camera",CAM_FOV=45)
call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,20,24],frame=0)
cube=obj("cube","authored cube",POS_X=-18,POS_Y=20,POS_Z=20,RGB_MUL="#2040e0")
control=obj("cube","never authored",POS_X=18,POS_Y=20,POS_Z=20,RGB_MUL="#e02040")
other=obj("cube","untouched enabled",POS_X=1000,POS_Y=20,POS_Z=20,RGB_MUL="#20e040")
call("set_playback",marker=0,playing=False)
def row(data,sid):
    return next(x for x in json.loads(data)["timelines"] if x["id"]==sid)
def smoke(data,sid):
    return {k:v for k,v in row(data,sid).items() if k.startswith("smoke_sim_")}
def settings():
    return call("get_timeline",save_id=cube)["smoke_simulation_settings"]
def configure(**args):
    return call("configure_smoke_simulation",save_id=cube,**args)
baseline={mode:render(camera,mode,"disabled-default")[0] for mode in modes}
default_path,default_source=save()
assert not smoke(default_source,cube) and not smoke(default_source,control) and not smoke(default_source,other)
other_settings=call("configure_smoke_simulation",save_id=other,enabled=True,emit=False,live_preview=False,density=0.75,buoyancy=1.25,dissipation=0.93,resolution=8)["smoke_simulation_settings"]
_,other_source=save()
other_authored=smoke(other_source,other)
assert len(other_authored)==10 and other_authored["smoke_sim_enabled"] and not other_authored["smoke_sim_baked"]
baseline={mode:render(camera,mode,"disabled-with-enabled-control")[0] for mode in modes}
custom=configure(enabled=True,emit=False,live_preview=False,density=2.75,
                 buoyancy=-0.75,dissipation=0.87,resolution=16)["smoke_simulation_settings"]
assert custom=={"emit":False,"live_preview":False,"density":2.75,"buoyancy":-0.75,
                "dissipation":0.87,"resolution":16,"baked":False},custom
_,enabled_source=save()
enabled=smoke(enabled_source,cube)
assert len(enabled)==10 and not enabled["smoke_sim_baked"] and enabled["smoke_sim_enabled"]
doc=json.loads(enabled_source)
for item in doc["timelines"]:
    if item["id"]==cube:
        item["smoke_sim_emission_strength"]=3.25
        item["smoke_sim_affect_simulations"]=False
seed=folder/"authored.miproject"
seed.write_text(json.dumps(doc),encoding="utf-8")
assert call("project_action",action="open",path=str(seed))["loaded"]
ready(seed)
assert settings()==custom
_,authored_source=save()
authored=smoke(authored_source,cube)
assert authored["smoke_sim_emission_strength"]==3.25 and authored["smoke_sim_affect_simulations"] is False
assert not smoke(authored_source,control) and smoke(authored_source,other)==other_authored
configure(enabled=False)
assert "smoke_simulation_settings" not in call("get_timeline",save_id=cube)
assert all(render(camera,mode,"disabled-authored")[0]==baseline[mode] for mode in modes)
assert configure(enabled=True)["smoke_simulation_settings"]==custom
_,direct_source=save()
assert smoke(direct_source,cube)==authored
configure(enabled=False)
assert all(render(camera,mode,"disabled-direct")[0]==baseline[mode] for mode in modes)
_,disabled_source=save()
expected=dict(authored,smoke_sim_enabled=False)
stored=smoke(disabled_source,cube)
assert not smoke(disabled_source,control) and smoke(disabled_source,other)==other_authored
(root/"authored.json").write_bytes(authored_source)
(root/"disabled.json").write_bytes(disabled_source)
assert call("project_action",action="open",path=str(seed))["loaded"]
ready(seed)
assert seed.read_bytes()==disabled_source
assert all(render(camera,mode,"disabled-reopened")[0]==baseline[mode] for mode in modes)
_,disabled_second=save()
assert smoke(disabled_second,cube)==stored and not smoke(disabled_second,control) and smoke(disabled_second,other)==other_authored
assert call("get_timeline",save_id=other)["smoke_simulation_settings"]==other_settings
assert save()[1]==disabled_second
reloaded=configure(enabled=True)["smoke_simulation_settings"]
_,reenabled=save()
actual=smoke(reenabled,cube)
assert not smoke(reenabled,control) and smoke(reenabled,other)==other_authored
(root/"reenabled.json").write_bytes(reenabled)
record={"expected_disabled":expected,"stored_disabled":stored,"expected_enabled":authored,
        "actual_enabled":actual,"expected_mcp":custom,"actual_mcp":reloaded,
        "default_omitted":True,"disabled_png_exact":True,"other_enabled_exact":True}
print("LATENT_SMOKE_ROUNDTRIP",json.dumps(record,sort_keys=True),flush=True)
(root/"report.json").write_text(json.dumps(record,indent=2),encoding="utf-8")
print("native disabled smoke direct reenable and neutral controls passed",flush=True)
assert stored==expected and actual==authored and reloaded==custom,record
print("native disabled unbaked smoke authored settings roundtrip exact",flush=True)

defaults={"smoke_sim_enabled":False,"smoke_sim_emit":True,"smoke_sim_live_preview":True,
          "smoke_sim_density":1,"smoke_sim_buoyancy":0.5,"smoke_sim_dissipation":0.98,
          "smoke_sim_emission_strength":0,"smoke_sim_resolution":32,"smoke_sim_baked":False,
          "smoke_sim_affect_simulations":True}
overrides={"smoke_sim_emit":False,"smoke_sim_live_preview":False,
           "smoke_sim_density":2,"smoke_sim_buoyancy":-0.25,"smoke_sim_dissipation":0.9,
           "smoke_sim_emission_strength":2,"smoke_sim_resolution":16,
           "smoke_sim_affect_simulations":False}
singles={key:obj("cube",key,POS_X=2000+i*20,POS_Y=20,POS_Z=20)
         for i,key in enumerate(overrides)}
_,single_seed=save()
assert all(not smoke(single_seed,sid) for sid in singles.values())
doc=json.loads(single_seed)
by_id={item["id"]:item for item in doc["timelines"]}
for key,sid in singles.items():
    by_id[sid][key]=overrides[key]
single_path=folder/"single-fields.miproject"
single_path.write_text(json.dumps(doc),encoding="utf-8")
assert call("project_action",action="open",path=str(single_path))["loaded"]
ready(single_path)
_,single_saved=save()
for key,sid in singles.items():
    expected=dict(defaults,**{key:overrides[key]})
    actual=smoke(single_saved,sid)
    assert actual==expected,(key,actual,expected)
assert not smoke(single_saved,control) and smoke(single_saved,other)==other_authored
assert save()[1]==single_saved
assert call("project_action",action="open",path=str(single_path))["loaded"]
ready(single_path)
for key,sid in singles.items():
    call("configure_smoke_simulation",save_id=sid,enabled=True)
_,single_enabled=save()
for key,sid in singles.items():
    expected=dict(defaults,**{key:overrides[key],"smoke_sim_enabled":True})
    actual=smoke(single_enabled,sid)
    assert actual==expected,(key,actual,expected)
    print("LATENT_SMOKE_SINGLE",key,json.dumps(actual,sort_keys=True),flush=True)
assert not smoke(single_enabled,control) and smoke(single_enabled,other)==other_authored
print("native each disabled smoke nondefault field preserved independently",flush=True)
