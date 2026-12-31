import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native spatial material graph regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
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



def png(path, baked, cutout):
    n = 192

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)

    rows = []
    for y in range(n):
        row = bytearray([0])
        for x in range(n):
            rgb = ((255, 0, 0) if (x // 64 + y // 64) % 2 == 0 else (0, 0, 255)) if baked else (255, 255, 255)
            alpha = 0 if cutout and (24 <= x % 64 < 40 and 24 <= y % 64 < 40) else 255
            row.extend((*rgb, alpha))
        rows.append(row)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def decode_png(image):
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
    assert (width, height, depth, compression, filtering, interlace) == (192, 192, 8, 0, 0, 0)
    assert color in (2, 6), color
    channels = 4 if color == 6 else 3
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    result = []
    prev = bytearray(stride)
    for y in range(height):
        method = raw[y * (stride + 1)]
        assert method <= 4
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = prev[x]
            c = prev[x - channels] if x >= channels else 0
            if method == 0:
                add = 0
            elif method == 1:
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
        result.extend(tuple(row[x:x + channels]) + (() if channels == 4 else (255,)) for x in range(0, stride, channels))
        prev = row
    return result


def render(camera, mode):
    kwargs = dict(camera_save_id=camera, renderer=mode, frame=0, width=192, height=192)
    if mode == "realistic":
        kwargs["samples"] = 2
    result = call("render_camera_frame", raw=True, **kwargs)
    return decode_png(base64.b64decode(result["content"][1]["data"], validate=True))


def compare(low, high, baked, spatial, label):
    assert [p[3] for p in baked] == [p[3] for p in spatial], (label, "alpha mismatch")
    # Both references independently identify the interior color, then erode one pixel.
    kinds = [0 if a == b == r else 1 if a != b and r == a else 2 if a != b and r == b else -1
             for a, b, r in zip(low, high, baked)]
    counts = [0, 0, 0]
    failures = []
    for y in range(1, 191):
        for x in range(1, 191):
            i = y * 192 + x
            k = kinds[i]
            if k < 0 or any(kinds[i + dy * 192 + dx] != k for dy in (-1, 0, 1) for dx in (-1, 0, 1)):
                continue
            counts[k] += 1
            if spatial[i] != baked[i]:
                failures.append((x, y, k, spatial[i], baked[i]))
    print(label, "exact interior classes:", counts, "mismatch:", len(failures), flush=True)
    assert counts[0] > 1000 and counts[1] > 100 and counts[2] > 100, (label, counts)
    assert not failures, (label, failures[:12])
    assert sum(kinds[i] in (1, 2) for i in range(len(kinds))) > 500
    assert spatial != low and spatial != high


def constant(rgb):
    return {"version": 1, "nodes": [{"id": 1, "op": "color", "value": rgb}], "outputs": {"tint": 1}}


def checker():
    return {"version": 2, "nodes": [{"id": 1, "op": "color", "value": [1, 0, 0]},
                                    {"id": 2, "op": "color", "value": [0, 0, 1]},
                                    {"id": 3, "op": "uv_checker", "cells": 3},
                                    {"id": 4, "op": "mix", "inputs": [1, 2, 3]}],
            "outputs": {"tint": 4}}


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-spatial-graph-") as tmp:
    folder = Path(tmp)
    call("project_action", action="new", name="spatial-graph", folder=tmp)
    camera = call("create_object", type="camera", name="camera")["save_id"]
    a = call("create_object", type="cube", name="checker", values={"POS_Z": 8})["save_id"]
    b = call("create_object", type="cube", name="ordinary", values={"POS_Y": 22, "POS_Z": 8,
                                                                    "RGB_MUL": "#00FF00"})["save_id"]
    call("camera_look_at", save_id=camera, pos=[-65, 0, 8], target=[0, 0, 8])
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_playback", marker=0, playing=False)
    modes = ("standard", "realistic")
    resources = {}
    for cutout in (False, True):
        for baked in (False, True):
            p = folder / f"texture-{int(cutout)}-{int(baked)}.png"
            png(p, baked, cutout)
            res = call("import_asset", type="texture", path=str(p))
            assert res["ready"], res
            resources[cutout, baked] = res["save_id"]

    graph = checker()
    references = {}
    for cutout in (False, True):
        if cutout:
            call("set_timeline_values", save_id=a, values={"METALLIC": .7, "ROUGHNESS": .3})
            call("create_object", type="point_light", name="point",
                 values={"POS_X": -30, "POS_Y": -35, "POS_Z": 50, "LIGHT_STRENGTH": 3, "LIGHT_RANGE": 180})
            spot = call("create_object", type="spot_light", name="spot",
                        values={"POS_X": -45, "POS_Y": 25, "POS_Z": 40, "ROT_X": 32, "ROT_Z": 119,
                                "LIGHT_STRENGTH": 2, "LIGHT_RANGE": 180})["save_id"]
            spot_values = call("get_timeline", save_id=spot)["values"]
            assert spot_values["ROT_X"] == 32 and spot_values["ROT_Z"] == 119, spot_values
        call("set_shader_graph", save_id=a, graph=None)
        call("bind_resource", save_id=a, slot="texture", resource_save_id=resources[cutout, True])
        baked = {mode: render(camera, mode) for mode in modes}
        call("bind_resource", save_id=a, slot="texture", resource_save_id=resources[cutout, False])
        original = {mode: render(camera, mode) for mode in modes}
        endpoints = []
        for rgb in ([1, 0, 0], [0, 0, 1]):
            call("set_shader_graph", save_id=a, graph=constant(rgb))
            endpoints.append({mode: render(camera, mode) for mode in modes})
        call("set_shader_graph", save_id=a, graph=None)
        assert {mode: render(camera, mode) for mode in modes} == original
        call("select_timelines", save_ids=[b])
        active = call("set_shader_graph", save_id=a, graph=graph)
        assert active["graph"] == graph and active["outputs"]["tint"] == {
            "type": "uv_checker", "cells": 3, "low": [1, 0, 0], "high": [0, 0, 1]}, active
        assert call("get_app_state")["selected_save_ids"] == [b]
        spatial = {mode: render(camera, mode) for mode in modes}
        for mode in modes:
            compare(endpoints[0][mode], endpoints[1][mode], baked[mode], spatial[mode], (cutout, mode))
        assert {mode: render(camera, mode) for mode in modes} == spatial
        call("history_action", action="undo")
        assert call("get_shader_graph", save_id=a)["graph"] is None
        assert {mode: render(camera, mode) for mode in modes} == original
        call("history_action", action="redo")
        assert call("get_shader_graph", save_id=a) == active
        assert {mode: render(camera, mode) for mode in modes} == spatial
        references[cutout] = spatial

    saved = call("project_action", action="save")
    assert saved["saved"]
    native = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert json.loads(records[a]["material_graph"]) == graph and "material_graph" not in records[b]
    templates = {entry["id"]: entry for entry in native["templates"]}
    assert templates[records[a]["temp"]]["shape"]["tex"] == resources[True, False]
    assert {mode: render(camera, mode) for mode in modes} == references[True]
    invalid = checker()
    invalid["outputs"]["roughness"] = 3
    call("set_shader_graph", save_id=a, graph=invalid, error=True)
    assert not call("get_app_state")["project_changed"]
    assert call("get_shader_graph", save_id=a)["graph"] == graph
    call("project_action", action="open", path=saved["path"])
    assert call("get_shader_graph", save_id=a)["graph"] == graph
    assert call("get_timeline", save_id=spot)["values"] == spot_values
    reopened = {mode: render(camera, mode) for mode in modes}
    for mode in modes:
        changed = [(i % 192, i // 192, actual, expected)
                   for i, (actual, expected) in enumerate(zip(reopened[mode], references[True][mode])) if actual != expected]
        print(mode, "reopen changed pixels", len(changed), "samples", changed[:8], flush=True)
        assert not changed, (mode, changed[:8])
    swapped = checker()
    swapped["nodes"][0]["value"] = [0, 0, 1]
    swapped["nodes"][1]["value"] = [1, 0, 0]
    swapped_active = call("set_shader_graph", save_id=a, graph=swapped)
    swapped_pixels = {mode: render(camera, mode) for mode in modes}
    assert all(swapped_pixels[mode] != references[True][mode] for mode in modes)
    math = checker()
    math["version"] = 3
    math["nodes"][3]["inputs"][2] = 5
    math["nodes"].append({"id": 5, "op": "one_minus", "inputs": [3]})
    math_active = call("set_shader_graph", save_id=a, graph=math)
    assert math_active["graph"] == math and math_active["outputs"] == swapped_active["outputs"]
    for mode in modes:
        assert render(camera, mode) == swapped_pixels[mode], (mode, "math mask inversion differs from V2")
    saved = call("project_action", action="save")
    assert saved["saved"]
    bad = dict(math, nodes=math["nodes"] + [{"id": 6, "op": "divide", "inputs": [3, 3]}])
    call("set_shader_graph", save_id=a, graph=bad, error=True)
    bad = dict(math, version=2)
    call("set_shader_graph", save_id=a, graph=bad, error=True)
    assert call("get_shader_graph", save_id=a) == math_active and not call("get_app_state")["project_changed"]
    call("history_action", action="undo")
    assert call("get_shader_graph", save_id=a) == swapped_active
    assert {mode: render(camera, mode) for mode in modes} == swapped_pixels
    call("history_action", action="redo")
    assert call("get_shader_graph", save_id=a) == math_active
    assert {mode: render(camera, mode) for mode in modes} == swapped_pixels
    saved = call("project_action", action="save")
    assert saved["saved"]
    native = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert json.loads(records[a]["material_graph"]) == math
    call("project_action", action="open", path=saved["path"])
    assert call("get_shader_graph", save_id=a) == math_active
    assert {mode: render(camera, mode) for mode in modes} == swapped_pixels
    call("set_shader_graph", save_id=a, graph=graph)
    assert {mode: render(camera, mode) for mode in modes} == references[True]
    copy_id = call("duplicate_timeline", save_id=a)["save_id"]
    assert call("get_shader_graph", save_id=copy_id)["graph"] == graph
    call("set_shader_graph", save_id=copy_id, graph=None)
    assert call("get_shader_graph", save_id=a)["graph"] == graph

print("spatial UV checker native render, texture alpha, V3 mask inversion, history, persistence and duplicate")
