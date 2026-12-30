import argparse
import base64
import hashlib
import json
import os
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


def expected(meta):
    x, y, w, h = [meta[k] for k in ("x", "y", "w", "h")]
    cx, cy = x + w / 2, y + h / 2
    if meta["mode"] == 4:
        lines = [(cx, y, cx, y + h), (x, cy, x + w, cy)]
    else:
        def rectangle(width, height):
            l, r = cx - width / 2, cx + width / 2
            u, b = cy - height / 2, cy + height / 2
            return [(l,u,r,u), (r,u,r,b), (r,b,l,b), (l,b,l,u)]
        if meta["mode"] == 5:
            lines = rectangle(w*.9,h*.9) + rectangle(w*.8,h*.8)
        elif w/h < 2.39:
            lines = rectangle(w,w/2.39)
        else:
            lines = rectangle(h*2.39,h)
    sx, sy = meta["pixel_w"]/meta["window_w"], meta["pixel_h"]/meta["window_h"]
    return [(x1*sx,y1*sy,x2*sx,y2*sy) for x1,y1,x2,y2 in lines], (sx,sy)


def wait_frame(path):
    for _ in range(20):
        if path.is_file():
            return path
        call("get_app_state")
    raise AssertionError(("native compositor capture missing", str(path)))


def observe(mode):
    base_dir = Path(os.environ["MINEIMATOR_COMPOSITION_CAPTURE_DIR"])
    mode_id = {"center":4,"safe_area":5,"cinema":6}[mode]
    present = decode(wait_frame(base_dir / f"{mode_id}-present.png").read_bytes())
    for view in ("main", "second"):
        base = base_dir / f"{mode_id}-{view}"
        meta = json.loads(wait_frame(base.with_suffix(".json")).read_text())
        before = decode(Path(str(base)+"-before.png").read_bytes())
        after = decode(Path(str(base)+"-after.png").read_bytes())
        width,height,c,old = before
        w,h,d,new = after
        pw,ph,pd,final = present
        assert (width,height,c)==(w,h,d)==(pw,ph,pd)==(meta["pixel_w"],meta["pixel_h"],c)
        assert meta["view"] == view and meta["mode"] == mode_id and meta["alpha"] > 0
        lines, scale = expected(meta)
        tolerance = max(2, math.ceil(max(scale)) + 1)
        coverage = [[False]*4 for _ in lines]
        visible = 0
        changed = 0
        for y,(prior,post) in enumerate(zip(old,new)):
            if prior == post:
                continue
            for x in range(width):
                p = x*c
                a,b = prior[p:p+3],post[p:p+3]
                if a == b:
                    continue
                changed += 1
                matches=[]
                for i,(x1,y1,x2,y2) in enumerate(lines):
                    if x1 == x2:
                        on = abs(x+.5-x1)<=tolerance and min(y1,y2)-tolerance<=y+.5<=max(y1,y2)+tolerance
                        along=(y+.5-min(y1,y2))/abs(y2-y1)
                    else:
                        on = abs(y+.5-y1)<=tolerance and min(x1,x2)-tolerance<=x+.5<=max(x1,x2)+tolerance
                        along=(x+.5-min(x1,x2))/abs(x2-x1)
                    if on:
                        matches.append(i)
                        coverage[i][min(3,max(0,int(along*4)))] = True
                assert matches, (mode,view,"unexpected changed pixel outside guide",x,y,lines,meta)
                if b == final[y][p:p+3] and a != b:
                    visible += 1
        print("native guide",mode,view,"changed",changed,"presented",visible,"coverage",coverage,"rect",meta,flush=True)
        assert changed and visible and all(all(quarter) for quarter in coverage), (mode,view,coverage,visible)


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
        actual = call("set_composition_guide", main_enabled=True, second_enabled=True)
        assert actual["mode"] == mode and actual["main_enabled"] and actual["second_enabled"] and actual["changed"]
        observe(mode)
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
