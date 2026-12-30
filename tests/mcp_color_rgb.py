import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import zlib
from png_corner import png_corner
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call_raw(name, args=None, error=False):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args or {}}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError")) == error, result
    return result

def call(name, /, **args):
    return json.loads(call_raw(name, args)["content"][0]["text"])

def grade():
    return call("get_color_grading")

def alpha_digest(png):
    offset, parts = 8, []
    while offset + 12 <= len(png):
        size, kind = struct.unpack_from(">I4s", png, offset)
        chunk = png[offset + 8:offset + 8 + size]
        if kind == b"IHDR":
            width, height, bits, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", chunk)
            assert (bits, compression, filtering, interlace) == (8, 0, 0, 0)
            channels = {2: 3, 6: 4}[color]
        elif kind == b"IDAT":
            parts.append(chunk)
        elif kind == b"IEND":
            break
        offset += 12 + size
    if channels == 3:
        return hashlib.sha256(bytes([255]) * (width * height)).hexdigest()
    raw = zlib.decompress(b"".join(parts))
    stride = width * channels
    assert len(raw) == height * (stride + 1)
    previous = bytearray(stride)
    alpha = bytearray()
    for y in range(height):
        kind = raw[y * (stride + 1)]
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        assert 0 <= kind <= 4
        for x in range(stride):
            left = row[x - channels] if x >= channels else 0
            up = previous[x]
            upper_left = previous[x - channels] if x >= channels else 0
            if kind == 1:
                predictor = left
            elif kind == 2:
                predictor = up
            elif kind == 3:
                predictor = (left + up) // 2
            elif kind == 4:
                p = left + up - upper_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upper_left)
                predictor = left if pa <= pb and pa <= pc else (up if pb <= pc else upper_left)
            else:
                predictor = 0
            row[x] = (row[x] + predictor) & 255
        alpha.extend(row[3::4])
        previous = row
    return hashlib.sha256(alpha).hexdigest()

def render(camera, transparent=False):
    state = call("get_app_state")
    output = {}
    for renderer in ("standard", "realistic", "quick"):
        result = call_raw("render_camera_frame", {
            "camera_save_id": camera, "renderer": renderer, "width": 320, "height": 180,
            "samples": 2, "frame": 0, "remove_background": transparent,
        })
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", png[16:24]) == (320, 180)
        output[renderer] = (hashlib.sha256(png).hexdigest(), png_corner(png), alpha_digest(png))
    assert call("get_app_state") == state
    return output

keys = ("lift_color", "grade_gamma_color", "gain_color")
neutral = ("#FFFFFF", "#FFFFFF", "#FFFFFF")

def colors():
    values = grade()
    return tuple(values[key] for key in keys)

def set_rgb(lift="#FFFFFF", gamma="#FFFFFF", gain="#FFFFFF"):
    values = (lift, gamma, gain)
    result = call("set_color_grading", **dict(zip(keys, values)))
    assert tuple(result[key] for key in keys) == tuple(value.upper() for value in values)
    return result

def chroma(hex_color):
    rgb = [int(hex_color[i:i + 2], 16) / 255.0 for i in (1, 3, 5)]
    mean = sum(rgb) / 3.0
    return [c - mean for c in rgb]

def expected(rgb, lift, gamma, gain):
    values = [channel / 255.0 for channel in rgb[:3]]
    offsets, gammas, gains = map(chroma, (lift, gamma, gain))
    lifted = [max(0.0, c + 0.25 * x * (1.0 - c)) for c, x in zip(values, offsets)]
    graded = [c ** (1.0 / (2.0 ** g)) * (2.0 ** a) for c, g, a in zip(lifted, gammas, gains)]
    return tuple(round(255 * min(1.0, max(0.0, c))) for c in graded)

def check_swatch(base, actual, params):
    for renderer in ("standard", "realistic"):
        original, result = base[renderer][1], actual[renderer][1]
        target = expected(original, *params)
        assert original[3] == result[3] == 255
        assert base[renderer][2] == actual[renderer][2]
        assert all(abs(a - b) <= 1 for a, b in zip(result[:3], target)), (
            renderer, original, result, target, params)
        assert base[renderer][0] != actual[renderer][0], (renderer, params, original, result)
        print("RGB_SWATCH", renderer, params, original, target, result, flush=True)
    assert base["quick"] == actual["quick"]

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-project-rgb-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="rgb", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="rgb camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="rgb gray", values={"POS_Z": 8, "RGB_MUL": "#808080"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45,
         sky_color="#7090A0", twilight=False, brightness=1)
    call("set_color_grading", tonemapper="aces", exposure=1, gamma=2.2, warmth=0, lift=0, grade_gamma=1, gain=1)
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"] and colors() == neutral
    path = saved["path"]
    clean = call("get_app_state")
    before = grade()
    base = render(camera)
    transparent = render(camera, True)
    assert not clean["project_changed"]
    assert set_rgb() == before and call("get_app_state") == clean

    for invalid in ({"lift_color": "FF0000"}, {"lift_color": "#GG0000"}, {"lift_color": "#+12345"},
                    {"grade_gamma_color": "#123"}, {"gain_color": "#12345678"}, {"gain_color": 123},
                    {"gain_color": True}, {"lift_color": "#FF0000", "grade_gamma_color": "#12345G"},
                    {"warmth": 0.5, "gain_color": "blue"}):
        call_raw("set_color_grading", invalid, error=True)
        assert grade() == before and call("get_app_state") == clean

    set_rgb("#FF0000")
    red = render(camera)
    check_swatch(base, red, ("#FF0000", "#FFFFFF", "#FFFFFF"))
    assert call("get_app_state")["project_changed"]
    assert call("history_action", action="undo")["ok"] and colors() == neutral
    assert render(camera) == base
    assert call("history_action", action="redo")["ok"] and colors()[0] == "#FF0000"
    assert render(camera) == red

    for params in (("#FFFFFF", "#00FF00", "#FFFFFF"), ("#FFFFFF", "#FFFFFF", "#0000FF"),
                   ("#D08040", "#4080D0", "#80D040")):
        set_rgb(*params)
        output = render(camera)
        check_swatch(base, output, params)

    combo = ("#D08040", "#4080D0", "#80D040")
    set_rgb(*combo)
    graded = render(camera)
    graded_transparent = render(camera, True)
    for renderer in ("standard", "realistic"):
        assert graded_transparent[renderer][1][3] == transparent[renderer][1][3] == 0
        assert graded_transparent[renderer][2] == transparent[renderer][2]

    set_rgb("#202020", "#777777", "#000000")
    assert render(camera) == base and render(camera, True) == transparent

    master = {"warmth": 0.6, "lift": 0.1, "grade_gamma": 1.4, "gain": 0.8}
    call("set_color_grading", **master)
    master_only = render(camera)
    set_rgb()
    assert render(camera) == master_only
    set_rgb(*combo)
    master_rgb = render(camera)
    assert all(master_rgb[r][0] != master_only[r][0] for r in ("standard", "realistic"))
    assert master_rgb["quick"] == master_only["quick"]
    assert all(grade()[k] == v for k, v in master.items())
    set_rgb("#444444", "#999999", "#333333")
    assert render(camera) == master_only
    set_rgb()

    effect = call("add_camera_effect", camera_save_id=camera, effect="color_correction")
    assert effect["ok"] and effect["effect_save_id"]
    call("set_timeline_values", save_id=effect["effect_save_id"], values={"CAM_FX_SATURATION": 0.6})
    camera_master = render(camera)
    assert all(camera_master[r][0] != master_only[r][0] for r in ("standard", "realistic"))
    set_rgb(*combo)
    camera_rgb = render(camera)
    assert all(camera_rgb[r][0] != camera_master[r][0] for r in ("standard", "realistic"))
    assert camera_rgb["quick"] == camera_master["quick"]
    assert call("project_action", action="save")["saved"]
    document = json.loads(Path(path).read_text(encoding="utf-8"))
    assert tuple(document["render"][key].upper() for key in
                 ("grade_lift_color", "grade_gamma_color", "grade_gain_color")) == combo
    assert call("project_action", action="open", path=path)["loaded"]
    assert colors() == combo and render(camera) == camera_rgb
    assert all(grade()[k] == v for k, v in master.items())
    clone = call("project_action", action="save_as", name="rgb clone", folder=str(root / "clone"))
    assert clone["saved"] and colors() == combo and render(camera) == camera_rgb
    clone_path = Path(clone["path"])
    clone_document = json.loads(clone_path.read_text(encoding="utf-8"))
    for key in ("grade_lift_color", "grade_gamma_color", "grade_gain_color"):
        del clone_document["render"][key]
    clone_path.write_text(json.dumps(clone_document), encoding="utf-8")
    assert call("project_action", action="open", path=str(clone_path))["loaded"]
    assert colors() == neutral and render(camera) == camera_master

    set_rgb(*combo)
    call("set_render_settings", preset="balanced.mirender", renderer="standard")
    assert colors() == combo and all(grade()[k] == v for k, v in master.items())
    call("project_action", action="new", name="rgb reset", folder=str(root / "reset"))
    assert colors() == neutral and grade()["warmth"] == 0

print("project RGB grading: independent chromatic swatch math, grayscale/master/Quick parity, alpha, camera composition, undo/redo, persistence, legacy defaults and preset independence")
