import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native viewport composition guide regression")
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if raw or error else json.loads(result["content"][0]["text"])


def render(camera, mode, frame):
    args = {"camera_save_id": camera, "renderer": mode, "frame": frame, "width": 192, "height": 128}
    if mode == "realistic":
        args["samples"] = 2
    result = call("render_camera_frame", raw=True, **args)
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", image[16:24]) == (192, 128)
    return hashlib.sha256(image).hexdigest()


def screenshot():
    result = call("capture_viewport", raw=True)
    return base64.b64decode(result["content"][0]["data"], validate=True)


def decode(image):
    assert image.startswith(b"\x89PNG\r\n\x1a\n")
    offset = 8
    compressed = bytearray()
    while offset < len(image):
        length, tag = struct.unpack(">I4s", image[offset:offset + 8])
        data = image[offset + 8:offset + 8 + length]
        if tag == b"IHDR":
            width, height, depth, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", data)
        elif tag == b"IDAT":
            compressed.extend(data)
        offset += length + 12
    assert (depth, compression, filtering, interlace) == (8, 0, 0, 0) and color in (2, 6)
    channels = 4 if color == 6 else 3
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    rows = []
    prev = bytearray(stride)
    for y in range(height):
        method = raw[y * (stride + 1)]
        assert method <= 4
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            if method == 0:
                break
            a = row[x - channels] if x >= channels else 0
            b = prev[x]
            c = prev[x - channels] if x >= channels else 0
            if method == 1:
                add = a
            elif method == 2:
                add = b
            elif method == 3:
                add = (a + b) // 2
            else:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                add = a if pa <= pb and pa <= pc else b if pb <= pc else c
            row[x] = (row[x] + add) & 255
        rows.append(bytes(row))
        prev = row
    return width, height, channels, rows


def guide_lines(before, after):
    width, height, c, oldrows = before
    w, h, d, rows = after
    assert (w, h, d) == (width, height, c), (w, h, d, width, height, c)
    longest_row = longest_col = 0
    cols = [0] * width
    for y, (old, new) in enumerate(zip(oldrows, rows)):
        run = 0
        for x in range(width):
            index = x * c
            delta = (new[index] - old[index], new[index + 1] - old[index + 1], new[index + 2] - old[index + 2])
            if min(delta) >= 0 and sum(delta) >= 45:
                run += 1
                cols[x] += 1
                longest_row = max(longest_row, run)
                longest_col = max(longest_col, cols[x])
            else:
                run = 0
                cols[x] = 0
    return longest_row, longest_col


def observe(mode, baseline):
    for _ in range(8):
        frame = decode(screenshot())
        row, col = guide_lines(baseline, frame)
        print("guide pixels", mode, row, col, flush=True)
        if mode == "cinema":
            if row >= 64 or col >= 64:
                return
        elif row >= 64 and col >= 48:
            return
    raise AssertionError(("native viewport guide lines missing", mode, row, col))


assert call("get_app_state")["assets_ready"]
initial = call("get_composition_guide")
with tempfile.TemporaryDirectory(prefix="minions-composition-") as tmp:
    call("project_action", action="new", name="composition", folder=tmp)
    camera = call("create_object", type="camera", name="composition camera",
                  values={"POS_X": -80, "POS_Y": 0, "POS_Z": 8,
                          "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 90, "CAM_FOV": 45})["save_id"]
    call("create_object", type="cube", name="composition subject", values={"POS_Z": 8, "RGB_MUL": "#ff4030"})
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_playback", marker=0, playing=False)
    call("select_timelines", save_ids=[])
    modes = ("standard", "realistic")
    renders = {mode: render(camera, mode, 0) for mode in modes}
    call("set_composition_guide", mode="center", main_enabled=False, second_enabled=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    app = call("get_app_state")
    guide = call("get_composition_guide")
    assert not app["project_changed"]
    for invalid in ({"mode": "unknown", "main_enabled": True}, {"mode": "safe_area", "second_enabled": 1},
                    {"mode": False}, {"main_enabled": "true"}):
        call("set_composition_guide", error=True, **invalid)
        assert call("get_app_state") == app and call("get_composition_guide") == guide
    assert not call("set_composition_guide", mode="center", main_enabled=False, second_enabled=False)["changed"]
    assert call("get_app_state") == app
    for mode in ("center", "safe_area", "cinema"):
        call("set_composition_guide", mode=mode, main_enabled=False, second_enabled=False)
        assert {renderer: render(camera, renderer, 0) for renderer in modes} == renders
        baseline = decode(screenshot())
        actual = call("set_composition_guide", main_enabled=True, second_enabled=True)
        assert actual["mode"] == mode and actual["main_enabled"] and actual["second_enabled"] and actual["changed"]
        observe(mode, baseline)
        assert {renderer: render(camera, renderer, 0) for renderer in modes} == renders
        assert not call("set_composition_guide", mode=mode, main_enabled=True, second_enabled=True)["changed"]
        assert call("get_app_state")["project_changed"] == (mode != "center")
    saved = call("project_action", action="save")
    assert saved["saved"]
    call("project_action", action="open", path=saved["path"])
    assert call("get_composition_guide")["mode"] == "cinema"
    assert {renderer: render(camera, renderer, 0) for renderer in modes} == renders
    for legacy in ("ruleofthirds", "radial", "triangle", "circular"):
        assert call("set_composition_guide", mode=legacy)["mode"] == legacy
        assert {renderer: render(camera, renderer, 0) for renderer in modes} == renders
    call("set_composition_guide", main_enabled=initial["main_enabled"], second_enabled=initial["second_enabled"])
print("native editor composition guides and unchanged camera exports passed", flush=True)
