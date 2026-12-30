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

def controls():
    values = grade()
    return values["contrast"], values["contrast_pivot"]

def expected(rgb, factor, pivot):
    return tuple(round(255 * min(1.0, max(0.0, (c / 255.0 - pivot) * factor + pivot)))
                 for c in rgb[:3])

def check(base, actual, factor, pivot):
    for renderer in ("standard", "realistic"):
        original, result = base[renderer][1], actual[renderer][1]
        target = expected(original, factor, pivot)
        assert original[3] == result[3] == 255
        assert base[renderer][2] == actual[renderer][2]
        assert all(abs(a - b) <= 1 for a, b in zip(result[:3], target)), (
            renderer, original, result, target, factor, pivot)
        assert base[renderer][0] != actual[renderer][0]
        print("CONTRAST_SWATCH", renderer, factor, pivot, original, target, result, flush=True)
    assert base["quick"] == actual["quick"]

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-project-contrast-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="contrast", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="contrast camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="contrast gray", values={"POS_Z": 8, "RGB_MUL": "#808080"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45,
         sky_color="#7090A0", twilight=False, brightness=1)
    call("set_color_grading", tonemapper="aces", exposure=1, gamma=2.2)
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"] and controls() == (1, 0.5)
    path = saved["path"]
    clean = call("get_app_state")
    before = grade()
    base = render(camera)
    transparent = render(camera, True)
    assert not clean["project_changed"]
    assert call("set_color_grading", contrast=1, contrast_pivot=0.5) == before
    assert call("get_app_state") == clean

    for invalid in ({"contrast": -0.01}, {"contrast": 4.01}, {"contrast": True},
                    {"contrast_pivot": "0.5"}, {"contrast_pivot": -0.01}, {"contrast_pivot": 1.01},
                    {"contrast": 1.5, "contrast_pivot": None}, {"warmth": 0.5, "contrast": "2"}):
        call_raw("set_color_grading", invalid, error=True)
        assert grade() == before and call("get_app_state") == clean

    call("set_color_grading", contrast_pivot=0.25)
    assert controls() == (1, 0.25)
    assert render(camera) == base and render(camera, True) == transparent
    assert call("history_action", action="undo")["ok"] and controls() == (1, 0.5)
    assert call("history_action", action="redo")["ok"] and controls() == (1, 0.25)

    call("set_color_grading", contrast=1.5)
    assert controls() == (1.5, 0.25)
    boosted = render(camera)
    check(base, boosted, 1.5, 0.25)
    boosted_transparent = render(camera, True)
    for renderer in ("standard", "realistic"):
        assert boosted_transparent[renderer][1][3] == transparent[renderer][1][3] == 0
        assert boosted_transparent[renderer][2] == transparent[renderer][2]
    assert call("history_action", action="undo")["ok"] and controls() == (1, 0.25)
    assert render(camera) == base
    assert call("history_action", action="redo")["ok"] and controls() == (1.5, 0.25)
    assert render(camera) == boosted

    for factor, pivot in ((0.5, 0.75), (0, 0.35), (0, 0), (0, 1)):
        result = call("set_color_grading", contrast=factor, contrast_pivot=pivot)
        assert (result["contrast"], result["contrast_pivot"]) == (factor, pivot)
        check(base, render(camera), factor, pivot)

    master = {"warmth": 0.6, "lift": 0.1, "grade_gamma": 1.4, "gain": 0.8,
              "lift_color": "#D08040", "grade_gamma_color": "#4080D0", "gain_color": "#80D040"}
    call("set_color_grading", contrast=1, contrast_pivot=0.9, **master)
    master_only = render(camera)
    call("set_color_grading", contrast_pivot=0)
    assert render(camera) == master_only
    call("set_color_grading", contrast=1.5, contrast_pivot=0.25)
    master_contrast = render(camera)
    check(master_only, master_contrast, 1.5, 0.25)
    assert all(grade()[k] == v for k, v in master.items())

    effect = call("add_camera_effect", camera_save_id=camera, effect="color_correction")
    assert effect["ok"] and effect["effect_save_id"]
    call("set_timeline_values", save_id=effect["effect_save_id"], values={"CAM_FX_SATURATION": 0.6})
    camera_contrast = render(camera)
    assert all(camera_contrast[r][0] != master_contrast[r][0] for r in ("standard", "realistic"))
    call("set_color_grading", contrast=1)
    camera_master = render(camera)
    assert all(camera_master[r][0] != camera_contrast[r][0] for r in ("standard", "realistic"))
    assert camera_master["quick"] == camera_contrast["quick"]
    call("set_color_grading", contrast=1.5, contrast_pivot=0.25)
    assert render(camera) == camera_contrast
    assert call("project_action", action="save")["saved"]
    doc = json.loads(Path(path).read_text(encoding="utf-8"))
    assert (doc["render"]["grade_contrast"], doc["render"]["grade_pivot"]) == (1.5, 0.25)
    assert call("project_action", action="open", path=path)["loaded"]
    assert controls() == (1.5, 0.25) and render(camera) == camera_contrast
    clone = call("project_action", action="save_as", name="contrast clone", folder=str(root / "clone"))
    assert clone["saved"] and controls() == (1.5, 0.25) and render(camera) == camera_contrast
    clone_path = Path(clone["path"])
    doc = json.loads(clone_path.read_text(encoding="utf-8"))
    for key in ("grade_contrast", "grade_pivot"):
        del doc["render"][key]
    clone_path.write_text(json.dumps(doc), encoding="utf-8")
    assert call("project_action", action="open", path=str(clone_path))["loaded"]
    assert controls() == (1, 0.5) and render(camera) == camera_master
    call("set_color_grading", contrast=1.5, contrast_pivot=0.25)
    call("set_render_settings", preset="balanced.mirender", renderer="standard")
    assert controls() == (1.5, 0.25) and all(grade()[k] == v for k, v in master.items())
    call("project_action", action="new", name="contrast reset", folder=str(root / "reset"))
    assert controls() == (1, 0.5) and grade()["warmth"] == 0

print("project contrast: independent swatch math, pivot-only exact bypass, alpha, Quick, camera composition, undo/redo, persistence, legacy defaults and preset independence")
