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

def compare(base, warm, cool):
    for renderer in ("standard", "realistic"):
        assert warm[renderer][0] != base[renderer][0] != cool[renderer][0], (renderer, base[renderer], warm[renderer], cool[renderer])
        assert warm[renderer][0] != cool[renderer][0], (renderer, base[renderer], warm[renderer], cool[renderer])
        b, w, c = base[renderer][1], warm[renderer][1], cool[renderer][1]
        assert b[3] == w[3] == c[3] == 255
        assert base[renderer][2] == warm[renderer][2] == cool[renderer][2]
        assert w[0] > b[0] > c[0] and w[2] < b[2] < c[2], (renderer, b, w, c)
        assert abs(w[1] - b[1]) <= 1 and abs(c[1] - b[1]) <= 1, (renderer, b, w, c)
    assert base["quick"] == warm["quick"] == cool["quick"]

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-project-warmth-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="warmth", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="warmth camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="warmth gray", values={"POS_Z": 8, "RGB_MUL": "#808080"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45,
         sky_color="#7090A0", twilight=False, brightness=1)
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    path = saved["path"]
    assert saved["saved"] and grade()["warmth"] == 0
    clean = call("get_app_state")
    base = render(camera)
    transparent = render(camera, True)
    assert call("set_color_grading", warmth=0)["warmth"] == 0
    assert call("get_app_state") == clean and not clean["project_changed"]

    for invalid in ({"warmth": -1.01}, {"warmth": 1.01}, {"warmth": "0.5"},
                    {"warmth": True}, {"exposure": 0.5, "warmth": 2}):
        before = grade()
        call_raw("set_color_grading", invalid, error=True)
        assert grade() == before and call("get_app_state") == clean

    assert call("set_color_grading", warmth=0.8)["warmth"] == 0.8
    assert call("get_app_state")["project_changed"]
    warm = render(camera)
    warm_transparent = render(camera, True)
    for renderer in ("standard", "realistic"):
        assert warm_transparent[renderer][1][3] == transparent[renderer][1][3] == 0
        assert warm_transparent[renderer][2] == transparent[renderer][2], renderer
    assert call("history_action", action="undo")["ok"] and grade()["warmth"] == 0
    assert render(camera) == base and render(camera, True) == transparent
    assert call("history_action", action="redo")["ok"] and grade()["warmth"] == 0.8
    assert render(camera) == warm

    assert call("set_color_grading", warmth=-0.8)["warmth"] == -0.8
    cool = render(camera)
    compare(base, warm, cool)
    assert call("project_action", action="save")["saved"]
    document = json.loads(Path(path).read_text(encoding="utf-8"))
    assert document["render"]["grade_warmth"] == -0.8
    assert call("project_action", action="open", path=path)["loaded"]
    assert grade()["warmth"] == -0.8 and render(camera) == cool
    assert call("set_color_grading", warmth=0)["warmth"] == 0
    assert render(camera) == base

    effect = call("add_camera_effect", camera_save_id=camera, effect="color_correction")
    assert effect["ok"] and effect["effect_save_id"]
    call("set_timeline_values", save_id=effect["effect_save_id"], values={"CAM_FX_SATURATION": 0.6})
    legacy = render(camera)
    assert all(legacy[renderer][0] != base[renderer][0] for renderer in ("standard", "realistic"))
    assert call("set_color_grading", warmth=0.8)["warmth"] == 0.8
    graded = render(camera)
    for renderer in ("standard", "realistic"):
        assert graded[renderer][0] != legacy[renderer][0]
    assert graded["quick"] == legacy["quick"]
    assert call("set_color_grading", warmth=0)["warmth"] == 0
    assert render(camera) == legacy

    assert call("set_color_grading", warmth=0.8)["warmth"] == 0.8
    assert call("project_action", action="save")["saved"]
    clone = call("project_action", action="save_as", name="warmth clone", folder=str(root / "clone"))
    assert clone["saved"] and grade()["warmth"] == 0.8
    assert render(camera) == graded
    call("project_action", action="new", name="warmth reset", folder=str(root / "reset"))
    assert grade()["warmth"] == 0

print("project warmth: warm/cool pixel direction, neutral and Quick PNG parity, alpha, camera grade composition, undo/redo, persist and Save As")
