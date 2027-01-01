import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native camera occlusion surface regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=False)
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
width, height = 192, 128
rid = 0


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                         "params": {"name": name, "arguments": args}}).encode(),
                         headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(request, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])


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


def render(camera, label):
    args = dict(camera_save_id=camera, renderer="quick", frame=0, width=width, height=height)
    png = base64.b64decode(call("render_camera_frame", raw=True, **args)["content"][1]["data"], validate=True)
    repeat = base64.b64decode(call("render_camera_frame", raw=True, **args)["content"][1]["data"], validate=True)
    assert repeat == png, ("nondeterministic native preview", label)
    (root/(label+".png")).write_bytes(png)
    return png


def changed(a,b):
    x,y = decode(a),decode(b)
    return sum(x[i:i+3] != y[i:i+3] for i in range(0,len(x),3))


def camera(name, pos):
    sid = call("create_object", type="camera", name=name, values={"CAM_FOV":45})["save_id"]
    call("camera_look_at", save_id=sid, pos=pos, target=[0,0,32], frame=0)
    return sid


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-occlusion-surface-") as folder:
    call("project_action", action="new", name="occlusion-surface", folder=folder)
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, wind=False,
         sunlight_strength=0, sunlight_color="#000000", ambient_color="#ffffff",
         sky_color="#101010")
    front = camera("front", [0,-180,40])
    side = camera("side", [-180,0,40])
    inside = camera("inside proxy", [0,-8,24])
    subject = call("create_object", type="cube", name="opaque subject",
        values={"POS_X":0,"POS_Y":0,"POS_Z":16,"SCA_X":4,"SCA_Y":4,"SCA_Z":4,"RGB_MUL":"#2b66d7"})["save_id"]
    blocker = call("create_object", type="cube", name="small prop",
        values={"POS_X":400,"POS_Y":400,"POS_Z":400,"SCA_X":0.5,"SCA_Y":0.5,"SCA_Z":0.5,"RGB_MUL":"#ff3030"})["save_id"]
    ids = (front,side,inside,subject,blocker)
    call("set_playback", marker=0, tempo=30, playing=False)
    call("select_timelines", save_ids=[subject])
    for sid,pos in ((front,[0,-180,40]),(side,[-180,0,40]),(inside,[0,-8,24]),(subject,[0,0,16])):
        assert call("get_timeline", save_id=sid)["world_pos"] == pos, sid

    def inspect(cam, pos, label, visual=True):
        call("set_timeline_values", save_id=blocker, frame=0,
             values=dict(zip(("POS_X","POS_Y","POS_Z"),pos)))
        call("set_playback", marker=0, playing=False)
        call("select_timelines", save_ids=[subject])
        assert call("get_timeline", save_id=blocker)["world_pos"] == pos
        saved = call("project_action", action="save")
        assert saved["saved"], saved
        project = Path(saved["path"])
        before_bytes = project.read_bytes()
        before = call("get_app_state")
        rows = {sid:call("get_timeline",save_id=sid) for sid in ids}
        assert not before["project_changed"] and before["timeline_marker"] == 0
        assert before["selected_save_ids"] == [subject], before
        args = dict(camera_save_id=cam,target_save_id=subject,half_extents=[8,8,8])
        result = call("check_camera_visibility",**args)
        assert result == call("check_camera_visibility",**args)
        assert call("get_app_state") == before
        assert {sid:call("get_timeline",save_id=sid) for sid in ids} == rows
        assert project.read_bytes() == before_bytes
        image = render(cam,label) if visual else None
        print("native occlusion surface", label, json.dumps(result,sort_keys=True),
              hashlib.sha256(image).hexdigest() if image is not None else "proxy only", flush=True)
        return result,image

    far = [400,400,400]
    clear,clear_png = inspect(front,far,"front-clear")
    enclosed,enclosed_png = inspect(front,[0,-10,19],"front-enclosed")
    foreground,foreground_png = inspect(front,[0,-96,29],"front-foreground")
    behind,behind_png = inspect(front,[0,70,19],"front-behind")
    side_clear,side_clear_png = inspect(side,far,"side-clear")
    side_enclosed,side_enclosed_png = inspect(side,[-10,0,19],"side-enclosed")
    side_foreground,side_foreground_png = inspect(side,[-96,0,29],"side-foreground")
    inside_clear,_ = inspect(inside,far,"inside-clear",False)

    def assert_visibility(row,fraction,occluders):
        assert row["visibility_fraction"] == fraction and row["occluded"] == (fraction == 0.0), row
        assert row["occluder_save_ids"] == occluders, row

    for row in (clear,behind,side_clear,inside_clear):
        assert_visibility(row,1.0,[])
    for row in (foreground,side_foreground):
        assert_visibility(row,0.8,[blocker])
    assert enclosed_png == clear_png and side_enclosed_png == side_clear_png, "enclosed prop changed actual opaque render"
    assert behind_png == clear_png, "behind prop changed actual opaque render"
    front_delta = changed(clear_png,foreground_png)
    side_delta = changed(side_clear_png,side_foreground_png)
    assert front_delta > 0 and side_delta > 0, (front_delta,side_delta)
    print("native foreground pixel differences",front_delta,side_delta,flush=True)
    for row in (enclosed,side_enclosed):
        assert_visibility(row,1.0,[])
    assert front_delta == 264 and side_delta == 264
    reference_clear = "26a400d7eb580c0e009ee5484106bf2de7af9aa12bc424849e4c7f1af1f67006"
    reference_foreground = "19e2280cce521517cf81547252676d1590a808c4f78dd4c781a12c25a0c0b156"
    for image in (clear_png,enclosed_png,behind_png,side_clear_png,side_enclosed_png):
        assert hashlib.sha256(image).hexdigest() == reference_clear
    for image in (foreground_png,side_foreground_png):
        assert hashlib.sha256(image).hexdigest() == reference_foreground
    print("native camera occlusion clips external proxy rays at the subject surface with exact baseline PNGs",flush=True)
