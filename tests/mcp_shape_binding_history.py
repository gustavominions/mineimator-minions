import argparse
import base64
import hashlib
import time
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import wave
import zlib

parser = argparse.ArgumentParser(description="native shape resource binding history regression for disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json",
                                                     "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def png(path, color):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    data = (b"\x00" + bytes(color) * 8) * 8
    path.write_bytes(b"\x89PNG\r\n\x1a\n" +
                     chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(data)) + chunk(b"IEND", b""))


def bind(sid, slot, res, *, error=False):
    out = call("bind_resource", save_id=sid, slot=slot, resource_save_id=res, error=error)
    if not error:
        assert out["ok"] and out["save_id"] == sid and out["resource_save_id"] == res, out
    return out


def saved_shapes(a, b):
    saved = call("project_action", action="save")
    assert saved["saved"], saved
    scene = Path(saved["path"])
    native = json.loads(scene.read_text(encoding="utf-8"))
    timelines = {entry["id"]: entry for entry in native["timelines"]}
    templates = {entry["id"]: entry for entry in native["templates"]}
    assert a in timelines and b in timelines, timelines
    a_temp = timelines[a]["temp"]
    b_temp = timelines[b]["temp"]
    assert a_temp != b_temp, timelines
    shapes = {}
    for sid, temp in ((a, a_temp), (b, b_temp)):
        shape = templates[temp]["shape"]
        shapes[sid] = {key: shape.get(key) for key in ("tex", "tex_material", "tex_normal")}
    return scene, shapes


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-shape-binding-") as tmp:
    folder = Path(tmp)
    red_path = folder / "solid-red.png"
    blue_path = folder / "solid-blue.png"
    silent_path = folder / "silent.wav"
    png(red_path, (230, 20, 15))
    png(blue_path, (12, 40, 235))
    with wave.open(str(silent_path), "wb") as audio:
        audio.setnchannels(1)
        audio.setsampwidth(2)
        audio.setframerate(8000)
        audio.writeframes(b"\x00" * 4000)
    call("project_action", action="new", name="shape-binding", folder=str(folder))
    a = call("create_object", type="cube", name="shape-a")["save_id"]
    b = call("create_object", type="cube", name="shape-b")["save_id"]
    textures = [call("import_asset", type="texture", path=str(path)) for path in (red_path, blue_path)]
    assert all(entry["ready"] for entry in textures), textures
    red, blue = (entry["save_id"] for entry in textures)
    silent = call("import_asset", type="sound", path=str(silent_path))["save_id"]
    assert len({red, blue, silent}) == 3
    call("rename_timeline", save_id=b, new_name="shape-b-final")
    scene, initial = saved_shapes(a, b)
    resources = {entry["save_id"] for entry in call("list_resources")["resources"]}
    assert {red, blue, silent} <= resources

    steps = [(a, "texture", red, "tex"), (a, "texture", blue, "tex"),
             (b, "material", red, "tex_material"), (b, "normal", blue, "tex_normal")]
    expected = [initial]
    for sid, slot, res, key in steps:
        call("select_timelines", save_ids=[b if sid == a else a])
        selected = call("get_app_state")["selected_save_ids"]
        bind(sid, slot, res)
        assert call("get_app_state")["selected_save_ids"] == selected
        next_state = {target: fields.copy() for target, fields in expected[-1].items()}
        next_state[sid][key] = res
        expected.append(next_state)
        _, now = saved_shapes(a, b)
        assert now == expected[-1], (slot, now, expected[-1])

    for index in range(len(steps) - 1, -1, -1):
        call("select_timelines", save_ids=[a if index % 2 else b])
        call("history_action", action="undo")
        _, now = saved_shapes(a, b)
        assert now == expected[index], ("undo did not restore the requested resource slot", index, now, expected[index])
        assert call("get_timeline", save_id=b)["name"] == "shape-b-final"

    for index in range(1, len(steps) + 1):
        call("select_timelines", save_ids=[b if index % 2 else a])
        call("history_action", action="redo")
        _, now = saved_shapes(a, b)
        assert now == expected[index], ("redo did not restore the requested resource slot", index, now, expected[index])

    final = expected[-1]
    selection = call("get_app_state")["selected_save_ids"]
    assert not call("get_app_state")["project_changed"]
    bind(b, "normal", blue)
    assert not call("get_app_state")["project_changed"]
    bind(a, "texture", silent, error=True)
    clean = call("get_app_state")
    assert not clean["project_changed"] and clean["selected_save_ids"] == selection, clean
    _, now = saved_shapes(a, b)
    assert now == final
    call("history_action", action="undo")
    _, now = saved_shapes(a, b)
    assert now == expected[-2], ("no-op or rejected binding changed history", now, expected[-2])
    call("history_action", action="redo")
    scene, now = saved_shapes(a, b)
    assert now == final
    assert {entry["save_id"] for entry in call("list_resources")["resources"]} == resources
    assert red_path.is_file() and blue_path.is_file() and silent_path.is_file()
    call("project_action", action="open", path=str(scene))
    _, now = saved_shapes(a, b)
    assert now == final
    assert {entry["save_id"] for entry in call("list_resources")["resources"]} == resources

print("shape texture, material and normal bindings preserve independent native history, resources, and saved project state")

with tempfile.TemporaryDirectory(prefix="minions-material-map-channels-") as tmp:
    folder=Path(tmp)
    call("project_action",action="new",name="material map channels",folder=tmp)
    camera=call("create_object",type="camera",name="camera")["save_id"]
    shape=call("create_object",type="cube",name="material swatch",values={"POS_Z":8,"SCA_X":3,"SCA_Y":3,"SCA_Z":3,"RGB_MUL":"#806040"})["save_id"]
    call("camera_look_at",save_id=camera,pos=[-100,0,50],target=[0,0,10])
    call("set_environment",sky_time=45,twilight=False,sky_clouds_show=False,ground_show=False,
         fog_show=False,sunlight_strength=0,sunlight_color="#000000",ambient_color="#202020")
    call("create_object",type="point_light",name="material light",values={"POS_X":-50,"POS_Y":-20,"POS_Z":80,"LIGHT_RANGE":240,"LIGHT_STRENGTH":1,"LIGHT_COLOR":"#FFFFFF"})
    call("set_playback",marker=0,playing=False)
    def material_png(path, rgba):
        def chunk(tag,data):
            return struct.pack(">I",len(data))+tag+data+struct.pack(">I",zlib.crc32(tag+data)&0xffffffff)
        rows=(b"\0"+bytes(rgba)*16)*16
        path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",16,16,8,6,0,0,0))+
                         chunk(b"IDAT",zlib.compress(rows))+chunk(b"IEND",b""))
    maps={
        "seus-a":(128,0,255,255),"seus-b":(128,0,255,64),"seus-dark":(128,0,0,255),
        "lab-a":(128,229,0,255),"lab-b":(128,255,255,255),"lab-rough":(0,229,0,255),
    }
    ids={}
    for name,rgba in maps.items():
        path=folder/(name+".png")
        material_png(path,rgba)
        resource=call("import_asset",type="texture",path=str(path))
        assert resource["ready"]
        ids[name]=resource["save_id"]
        bind(shape,"material",ids[name])
    saved=Path(call("project_action",action="save")["path"])
    document=json.loads(saved.read_bytes())
    resources={res["id"]:res for res in document["resources"]}
    assert set(ids.values())<=set(resources)
    for name,sid in ids.items():
        resources[sid]["material_format"]=1 if name.startswith("seus") else 2
    document["render"]["materials"]["material_maps"]=True
    document["render"]["materials"]["block_emissive"]=1.0
    reference=saved.with_name("explicit-map-formats.miproject")
    reference.write_text(json.dumps(document),encoding="utf-8")
    assert call("project_action",action="open",path=str(reference))["loaded"]
    def wait_resources(project):
        deadline=time.monotonic()+30
        while True:
            app=call("get_app_state")
            listed=call("list_resources")
            alive={entry["save_id"]:entry for entry in listed["resources"]}
            expected=set(ids.values())
            if (app["assets_ready"] and not app["window_state"] and
                Path(app["project_file"]).resolve()==project.resolve() and
                expected<=set(alive) and all(alive[sid]["ready"] for sid in expected)):
                print("native map resource readiness",json.dumps([alive[sid] for sid in sorted(expected)],sort_keys=True),flush=True)
                return
            assert time.monotonic()<deadline,(app,listed,call("get_asset_diagnostics"),sorted(expected))
            time.sleep(.2)
    wait_resources(reference)
    diagnostics=call("get_asset_diagnostics")
    print("native map save-inventory diagnostics",json.dumps(diagnostics,sort_keys=True),flush=True)
    def assert_binding(name):
        current=Path(call("project_action",action="save")["path"])
        doc=json.loads(current.read_bytes())
        resources={entry["id"]:entry for entry in doc["resources"]}
        timelines={entry["id"]:entry for entry in doc["timelines"]}
        templates={entry["id"]:entry for entry in doc["templates"]}
        sid=ids[name]
        assert templates[timelines[shape]["temp"]]["shape"]["tex_material"]==sid, templates[timelines[shape]["temp"]]
        assert resources[sid].get("material_format",2)==(1 if name.startswith("seus") else 2), resources[sid]
        assert doc["render"]["materials"]["material_maps"] and doc["render"]["materials"]["block_emissive"]==1,doc["render"]["materials"]
    def renders():
        global rid
        result={}
        for mode,render_pass in (("standard","combined"),("realistic","combined"),("realistic","emissive"),("realistic","roughness"),("realistic","metallic")):
            rid+=1
            request=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                "params":{"name":"render_camera_frame","arguments":{"camera_save_id":camera,"renderer":mode,
                    "frame":0,"width":192,"height":192,"samples":2,"render_pass":render_pass,"remove_background":True}}}).encode(),
                headers={"Content-Type":"application/json","Accept":"application/json"})
            with urllib.request.urlopen(request,timeout=120) as response:
                reply=json.load(response)["result"]
            assert not reply.get("isError",False),reply
            key=mode if render_pass=="combined" else render_pass
            png_data=base64.b64decode(reply["content"][1]["data"])
            assert struct.unpack(">II",png_data[16:24])==(192,192),(key,len(png_data))
            result[key]=hashlib.sha256(png_data).hexdigest()
        print("native map render digests",json.dumps(result,sort_keys=True),flush=True)
        return result
    bind(shape,"material",ids["seus-a"])
    assert_binding("seus-a")
    seus=renders()
    bind(shape,"material",ids["seus-b"])
    assert_binding("seus-b")
    assert renders()==seus
    bind(shape,"material",ids["seus-dark"])
    assert_binding("seus-dark")
    dark=renders()
    assert dark["emissive"]!=seus["emissive"],("native emissive pass unchanged",dark,seus)
    assert dark["realistic"]!=seus["realistic"],("native combined effect unchanged",dark,seus)
    assert dark["roughness"]==seus["roughness"] and dark["metallic"]==seus["metallic"],(dark,seus)
    call("history_action",action="undo")
    assert_binding("seus-b")
    assert renders()==seus
    bind(shape,"material",ids["lab-a"])
    assert_binding("lab-a")
    lab=renders()
    bind(shape,"material",ids["lab-b"])
    assert_binding("lab-b")
    assert renders()==lab
    bind(shape,"material",ids["lab-rough"])
    assert_binding("lab-rough")
    rough=renders()
    assert rough["roughness"]!=lab["roughness"],("native roughness pass unchanged",rough,lab)
    assert rough["realistic"]!=lab["realistic"],("native combined effect unchanged",rough,lab)
    assert rough["metallic"]==lab["metallic"] and rough["emissive"]==lab["emissive"],(rough,lab)
    call("history_action",action="undo")
    assert_binding("lab-b")
    assert renders()==lab
    saved=Path(call("project_action",action="save")["path"])
    reopened=json.loads(saved.read_bytes())
    native_formats={res["id"]:res.get("material_format",2) for res in reopened["resources"]}
    assert all(native_formats[sid]==(1 if name.startswith("seus") else 2) for name,sid in ids.items())
    assert call("project_action",action="open",path=str(saved))["loaded"]
    wait_resources(saved)
    assert_binding("lab-b")
    assert renders()==lab
    bind(shape,"material",ids["lab-a"])
    assert_binding("lab-a")
    assert renders()==lab
    saved=Path(call("project_action",action="save")["path"])
    assert call("project_action",action="open",path=str(saved))["loaded"]
    wait_resources(saved)
    assert_binding("lab-a")
    assert renders()==lab
print("native SEUS and LabPBR map channel render semantics, history and reopen passed")
