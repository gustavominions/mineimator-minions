import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--neutral-output", required=True, type=Path)
parser.add_argument("--baseline", action="store_true")
parser.add_argument("--reference", type=Path)
opts = parser.parse_args()
assert opts.baseline != bool(opts.reference)
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, *, raw=False, error=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if raw or error else json.loads(result["content"][0]["text"])

WIDTH = HEIGHT = 256
def render(camera):
    state = call("get_app_state")
    if not state["render_queue"]["editor_idle"]:
        initial = state
        expected_idle = copy.deepcopy(initial)
        expected_idle["render_queue"]["editor_idle"] = True
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            time.sleep(.1)
            state = call("get_app_state")
            if state["render_queue"]["editor_idle"]:
                assert state == expected_idle, (initial,state)
                break
            assert state == initial, (initial,state)
        else:
            raise AssertionError(("editor did not become idle", state))
    assert state["render_queue"]["editor_idle"]
    images = {}
    for renderer in ("standard", "realistic", "quick"):
        result = call("render_camera_frame", raw=True, renderer=renderer, camera_save_id=camera,
                      frame=0, width=WIDTH, height=HEIGHT, samples=2)
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II", png[16:24]) == (WIDTH, HEIGHT)
        images[renderer] = png
    assert call("get_app_state") == state
    return images

def hashes(images):
    return {renderer: hashlib.sha256(png).hexdigest() for renderer, png in images.items()}

def png_pixels(png):
    offset, compressed = 8, []
    while offset + 12 <= len(png):
        size, kind = struct.unpack_from(">I4s", png, offset)
        data = png[offset + 8:offset + 8 + size]
        if kind == b"IHDR":
            width, height, bits, color, comp, filt, interlace = struct.unpack(">IIBBBBB", data)
            assert (bits, comp, filt, interlace) == (8, 0, 0, 0)
            channels = {2: 3, 6: 4}[color]
        elif kind == b"IDAT":
            compressed.append(data)
        elif kind == b"IEND":
            break
        offset += size + 12
    raw = zlib.decompress(b"".join(compressed))
    stride = width * channels
    assert len(raw) == height * (stride + 1)
    prior = bytearray(stride)
    pixels = bytearray()
    for y in range(height):
        i = y * (stride + 1)
        mode, row = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        assert mode <= 4
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = prior[x]
            c = prior[x - channels] if x >= channels else 0
            if mode == 1:
                v = a
            elif mode == 2:
                v = b
            elif mode == 3:
                v = (a + b) // 2
            elif mode == 4:
                p = a + b - c
                v = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            else:
                v = 0
            row[x] = (row[x] + v) & 255
        if channels == 4:
            pixels.extend(row)
        else:
            for x in range(0, stride, 3):
                pixels.extend(row[x:x+3])
                pixels.append(255)
        prior = row
    return bytes(pixels)



def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)

def gobo_png():
    pixels = b"".join(b"\0" + b"".join(bytes((255 if x < 8 else 64, 255 if y < 8 else 128, 255, 255))
                                     for x in range(16)) for y in range(16))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b"")

def changed(a, b, modes=("standard", "realistic")):
    assert all(a[r] != b[r] for r in modes), (hashes(a), hashes(b))

def area_shape(sid):
    info = call("get_timeline", save_id=sid)
    return info["area_light_shape"], info["values"]

def set_shape(sid, shape, expected):
    result = call("set_area_light_shape", save_id=sid, shape=shape)
    assert result == {"save_id": sid, "shape": shape, "changed": expected}, result
    assert area_shape(sid)[0] == shape

def radial_oracle(off, rectangle, disk):
    off, rectangle, disk = (png_pixels(image["standard"]) for image in (off, rectangle, disk))
    def rgb(pixels, x, y):
        i = (y * WIDTH + x) * 4
        return pixels[i:i+3]
    points = [(x, y) for y in range(HEIGHT) for x in range(WIDTH)
              if rgb(off, x, y) != rgb(rectangle, x, y)]
    assert len(points) > 256
    left, right = min(x for x,y in points), max(x for x,y in points)
    top, bottom = min(y for x,y in points), max(y for x,y in points)
    assert right-left > 24 and bottom-top > 24 and left > 0 and top > 0 and right < WIDTH-1 and bottom < HEIGHT-1
    def sample(fx, fy):
        return round(left+(right-left)*fx), round(top+(bottom-top)*fy)
    x, y = sample(.5, .5)
    assert rgb(rectangle, x, y) == rgb(disk, x, y) != rgb(off, x, y)
    for fx, fy in ((.1,.1),(.1,.9),(.9,.1),(.9,.9)):
        x, y = sample(fx, fy)
        assert rgb(rectangle,x,y) != rgb(off,x,y) == rgb(disk,x,y), (fx,fy,x,y)
    changed_disk = sum(rgb(off,x,y) != rgb(disk,x,y) for y in range(HEIGHT) for x in range(WIDTH))
    assert 0.5 < changed_disk / len(points) < 0.9, (len(points), changed_disk)
    print("AREA_DISK_FOOTPRINT", (left,top,right,bottom), len(points), changed_disk, flush=True)

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-area-disk-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="area projection fixture", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="top camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[0, 0, 200], target=[0, 0, 0])
    call("set_timeline_values", save_id=camera, values={"ROT_X": 90, "ROT_Z": 0, "CAM_FOV": 60})
    call("set_environment", sunlight_strength=0, sunlight_color="#000000", ambient_color="#101010",
         ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45, twilight=False, brightness=1)
    floor = call("create_object", type="cube", name="floor", values={"POS_Z": -6,"SCA_X": 10,"SCA_Y": 10,
                 "SCA_Z": .25,"RGB_MUL":"#808080"})["save_id"]
    area = call("create_object", type="area_light", name="projector",
                values={"POS_X":0,"POS_Y":0,"POS_Z":80,"ROT_X":90,"ROT_Z":0,"LIGHT_RANGE":200,
                        "LIGHT_STRENGTH":3,"LIGHT_VOLUME_STRENGTH":3,"LIGHT_COLOR":"#FFFFFF",
                        "LIGHT_AREA_SIZE_X":80,"LIGHT_AREA_SIZE_Z":80})["save_id"]
    call("set_playback", marker=0, playing=False)
    call("set_timeline_flags", save_id=area, hide=True)
    off = render(camera)
    call("set_timeline_flags", save_id=area, hide=False)
    rect = render(camera)
    changed(rect, off)
    assert render(camera) == rect
    neutral = {"off":hashes(off),"square":hashes(rect)}
    call("set_timeline_values", save_id=area, values={"LIGHT_AREA_SIZE_Z":48})
    stretched = render(camera)
    changed(stretched, rect)
    neutral["rectangle"] = hashes(stretched)
    call("set_timeline_values", save_id=area, values={"LIGHT_AREA_SIZE_Z":80})
    assert render(camera) == rect
    transparent = call("create_object", type="cube", name="translucent", values={"POS_X":-18,"POS_Z":8,
                           "ALPHA":.5,"RGB_MUL":"#A0A0FF"})["save_id"]
    texture = root / "gobo.png"
    texture.write_bytes(gobo_png())
    res = call("import_asset", path=str(texture), type="texture")
    assert res["ready"]
    call("set_timeline_values", save_id=area, values={"TEXTURE_OBJ":res["save_id"],
                         "LIGHT_SPOT_GOBO_H_OFFSET":.25,"LIGHT_SPOT_GOBO_V_REPEAT":2})
    gobo = render(camera)
    changed(gobo, rect)
    neutral["gobo_translucent"] = hashes(gobo)
    call("set_timeline_flags", save_id=transparent, hide=True)
    call("set_timeline_values", save_id=area, values={"TEXTURE_OBJ":None,
                         "LIGHT_SPOT_GOBO_H_OFFSET":0,"LIGHT_SPOT_GOBO_V_REPEAT":1})
    assert render(camera) == rect

    volume = call("create_object", type="cube", name="fog volume", values={"POS_Z":20,"SCA_X":6,"SCA_Y":6,
                  "SCA_Z":3,"FOG_VOLUME_ENABLED":True,"FOG_VOLUME_DENSITY":.08,
                  "FOG_VOLUME_SCATTERING":1,"FOG_VOLUME_COLOR":"#FFFFFF"})["save_id"]
    call("set_timeline_flags", save_id=floor, hide=True)
    fog_rect = render(camera)
    call("set_timeline_flags", save_id=area, hide=True)
    fog_off = render(camera)
    changed(fog_rect, fog_off)
    call("set_timeline_flags", save_id=area, hide=False)
    assert render(camera) == fog_rect
    neutral["fog_rectangle"], neutral["fog_off"] = hashes(fog_rect), hashes(fog_off)
    call("set_timeline_flags", save_id=volume, hide=True)
    call("set_timeline_flags", save_id=floor, hide=False)
    assert render(camera) == rect
    opts.neutral_output.write_text(json.dumps(neutral,sort_keys=True),encoding="utf-8")
    print("AREA_RECTANGLE_NEUTRAL", neutral, flush=True)
    if not opts.baseline:
        assert neutral == json.loads(opts.reference.read_text(encoding="utf-8"))
        saved = call("project_action", action="save")
        assert saved["saved"] and json.loads(Path(saved["path"]).read_bytes())["format"] == 38
        state = call("get_app_state")
        initial = area_shape(area)
        assert initial[0] == "rectangle"
        set_shape(area,"rectangle",False)
        assert area_shape(area) == initial and call("get_app_state") == state
        for args in ({"save_id":floor,"shape":"disk"},{"save_id":area,"shape":"ellipse"},
                     {"save_id":area,"shape":True},{"save_id":area},{"save_id":area,"shape":"disk","frame":0},
                     {"save_id":"missing","shape":"disk"}):
            call("set_area_light_shape", error=True, **args)
            assert area_shape(area) == initial and call("get_app_state") == state
        call("set_timeline_flags",save_id=area,lock=True)
        call("set_area_light_shape",save_id=area,shape="disk",error=True)
        assert area_shape(area) == initial
        call("set_timeline_flags",save_id=area,lock=False)

        set_shape(area,"disk",True)
        assert area_shape(area)[1] == initial[1]
        disk = render(camera)
        changed(disk,rect)
        radial_oracle(off,rect,disk)
        assert render(camera) == disk
        call("select_timelines", save_ids=[floor])
        assert call("history_action", action="undo")["ok"]
        assert area_shape(area) == initial and render(camera) == rect
        assert call("history_action", action="redo")["ok"]
        assert area_shape(area)[0] == "disk" and render(camera) == disk
        assert call("project_action",action="save")["saved"]
        state = call("get_app_state")
        set_shape(area,"disk",False)
        assert call("get_app_state") == state

        for z in (0,190):
            call("set_timeline_values",save_id=area,values={"LIGHT_AREA_SIZE_Z":z})
            assert render(camera) == disk
        call("set_timeline_flags",save_id=area,hide=True)
        current_off = render(camera)
        assert current_off == off, (hashes(current_off),hashes(off))
        call("set_timeline_flags",save_id=area,hide=False)
        assert render(camera) == disk
        call("set_timeline_values",save_id=area,values={"LIGHT_AREA_SIZE_X":0})
        assert area_shape(area)[1]["LIGHT_AREA_SIZE_X"] == 0
        zero_disk = render(camera)
        print("AREA_DISK_ZERO", hashes(zero_disk), hashes(current_off), area_shape(area), flush=True)
        assert zero_disk == current_off, (hashes(zero_disk),hashes(current_off))
        set_shape(area,"rectangle",True)
        zero_rectangle = render(camera)
        print("AREA_RECTANGLE_ZERO_LEGACY", hashes(zero_rectangle), hashes(current_off), hashes(rect), flush=True)
        assert all(zero_rectangle[r] == current_off[r] for r in ("standard","realistic"))
        assert zero_rectangle["quick"] == rect["quick"]
        set_shape(area,"disk",True)
        assert render(camera) == current_off
        call("set_timeline_values",save_id=area,values={"LIGHT_AREA_SIZE_X":80,"LIGHT_AREA_SIZE_Z":80})
        assert render(camera) == disk
        set_shape(area,"rectangle",True)
        assert render(camera) == rect
        set_shape(area,"disk",True)
        assert render(camera) == disk

        call("set_timeline_flags",save_id=transparent,hide=False)
        call("set_timeline_values",save_id=area,values={"TEXTURE_OBJ":res["save_id"],
              "LIGHT_SPOT_GOBO_H_OFFSET":.25,"LIGHT_SPOT_GOBO_V_REPEAT":2})
        gobo_disk = render(camera)
        changed(gobo_disk,gobo)
        call("set_timeline_flags",save_id=transparent,hide=True)
        call("set_timeline_values",save_id=area,values={"TEXTURE_OBJ":None,
                         "LIGHT_SPOT_GOBO_H_OFFSET":0,"LIGHT_SPOT_GOBO_V_REPEAT":1})
        assert render(camera) == disk
        call("set_timeline_flags",save_id=volume,hide=False)
        call("set_timeline_flags",save_id=floor,hide=True)
        fog_disk = render(camera)
        changed(fog_disk,fog_rect)
        assert render(camera) == fog_disk
        call("set_timeline_flags",save_id=volume,hide=True)
        call("set_timeline_flags",save_id=floor,hide=False)
        assert render(camera) == disk

        duplicate = call("duplicate_timeline",save_id=area)["save_id"]
        assert duplicate != area and area_shape(duplicate)[0] == "disk"
        call("select_timelines",save_ids=[floor])
        assert call("history_action",action="undo")["ok"]
        call("get_timeline",save_id=duplicate,error=True)
        assert call("history_action",action="redo")["ok"] and area_shape(duplicate)[0] == "disk"
        call("delete_timeline",save_id=duplicate)
        assert call("history_action",action="undo")["ok"] and area_shape(duplicate)[0] == "disk"
        assert call("history_action",action="redo")["ok"]
        assert render(camera) == disk
        out = root / "unsupported.miobject"
        call("export_rig",save_id=area,output_path=str(out),error=True)
        assert not out.exists()

        saved = call("project_action",action="save")
        doc = json.loads(Path(saved["path"]).read_bytes())
        assert doc["format"] == 42
        assert [tl["id"] for tl in doc["timelines"] if tl.get("area_disk")] == [area]
        assert call("project_action",action="open",path=saved["path"])["loaded"]
        assert area_shape(area)[0] == "disk" and render(camera) == disk
        state = call("get_app_state")
        for tag, tweak in (("old",lambda d:d.update(format=38)),
                           ("missing",lambda d:next(t for t in d["timelines"] if t["id"]==area).pop("area_disk")),
                           ("false",lambda d:next(t for t in d["timelines"] if t["id"]==area).update(area_disk=False)),
                           ("number",lambda d:next(t for t in d["timelines"] if t["id"]==area).update(area_disk=1)),
                           ("string",lambda d:next(t for t in d["timelines"] if t["id"]==area).update(area_disk="true")),
                           ("non-area",lambda d:next(t for t in d["timelines"] if t["id"]==floor).update(area_disk=True))):
            invalid = copy.deepcopy(doc)
            tweak(invalid)
            path = root / (tag+".miproject")
            path.write_text(json.dumps(invalid),encoding="utf-8")
            call("project_action",action="open",path=str(path),error=True)
            assert call("get_app_state") == state and area_shape(area)[0] == "disk"
        assert render(camera) == disk

        character = call("create_object",type="character",name="pose model")["save_id"]
        pose = call("pose_library",action="capture",save_id=character,name="pose")
        curve = call("create_object",type="cube",name="curve")["save_id"]
        call("add_keyframe",save_id=curve,frame=0,values={"POS_X":0})
        call("add_keyframe",save_id=curve,frame=10,values={"POS_X":10})
        call("set_keyframe_channel_curve",save_id=curve,frame=0,channel="POS_X",ease_in=[.2,.8],ease_out=[.7,.1])
        source = call("create_object",type="cube",name="layer source")["save_id"]
        target = call("create_object",type="cube",name="layer target")["save_id"]
        call("add_keyframe",save_id=source,frame=0,values={"POS_X":1})
        call("add_keyframe",save_id=source,frame=10,values={"POS_X":4})
        clip = call("create_animation_layer_clip",save_id=source,name="layer",start_frame=0,end_frame=10)["clip_id"]
        call("set_animation_layer",save_id=target,clip_id=clip,start_frame=0)
        layers = call("list_animation_layers",include_keys=True)
        saved = call("project_action",action="save")
        combined = json.loads(Path(saved["path"]).read_bytes())
        assert combined["format"] == 42 and combined["pose_library"]["poses"] == [pose]
        assert combined["animation_layers"]["clips"]
        encoded = next(t for t in combined["timelines"] if t["id"]==curve)["keyframes"]["0"]["CHANNEL_CURVES"]
        assert json.loads(encoded)["POS_X"] == [[.2,.8],[.7,.1]]
        assert call("project_action",action="open",path=saved["path"])["loaded"]
        assert area_shape(area)[0] == "disk"
        assert call("pose_library",action="get",pose_id=pose["id"]) == pose
        assert call("list_animation_layers",include_keys=True) == layers
        invalid = copy.deepcopy(combined)
        invalid["format"] = 41
        path = root / "downgrade.miproject"
        path.write_text(json.dumps(invalid),encoding="utf-8")
        state = call("get_app_state")
        call("project_action",action="open",path=str(path),error=True)
        assert call("get_app_state") == state and area_shape(area)[0] == "disk"
        set_shape(area,"rectangle",True)
        saved = call("project_action",action="save")
        current = json.loads(Path(saved["path"]).read_bytes())
        assert current["format"] == 41 and current["animation_layers"] == combined["animation_layers"]
        assert current["pose_library"] == combined["pose_library"]
        assert next(t for t in current["timelines"] if t["id"]==curve)["keyframes"]["0"]["CHANNEL_CURVES"] == encoded
        assert all("area_disk" not in t for t in current["timelines"])
        print("native disk area: exact previous rectangle renders, independent radial footprint, fog, gobo, alpha, no-op/history, duplicate/delete, strict format42 and combined project persistence")
