import argparse
import base64
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native UV gradient material graph regression")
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



STEPS = 8
LOW = (230, 20, 35)
HIGH = (12, 201, 255)


def ramp(bin):
    den = STEPS - 1
    return tuple((a * (den - bin) + b * bin + den // 2) // den for a, b in zip(LOW, HIGH))


def png(path, axis, cutout, cells=0):
    n = 128
    if cutout and cells:
        assert n % (2*cells) == 0

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)

    rows = []
    for y in range(n):
        row = bytearray([0])
        for x in range(n):
            index=x if axis=="u" else y
            rgb=(HIGH if (index*2*cells//n)&1 else LOW) if cells else ramp(index*STEPS//n) if axis else (255,255,255)
            alpha = 0 if cutout and 12 <= x % 32 < 20 and 12 <= y % 32 < 20 else 255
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


def uniform(rgb):
    return {"version": 1, "nodes": [{"id": 1, "op": "color", "value": [v / 255 for v in rgb]}],
            "outputs": {"tint": 1}}


def gradient(axis, steps=STEPS):
    return {"version": 4, "nodes": [
        {"id": 1, "op": "color", "value": [v / 255 for v in LOW]},
        {"id": 2, "op": "color", "value": [v / 255 for v in HIGH]},
        {"id": 3, "op": "uv_gradient", "axis": axis, "steps": steps, "inputs": [1, 2]}],
        "outputs": {"tint": 3}}


def compare(baked, actual, bands, label):
    count=len(bands)
    assert [p[3] for p in baked] == [p[3] for p in actual], (label, "alpha mismatch")
    kinds = []
    for i, pixel in enumerate(baked):
        matches = [k for k in range(count) if bands[k][i] == pixel]
        kinds.append(matches[0] if len(matches) == 1 else count if len(matches) == count else -1)
    counts = [0] * (count + 1)
    failures = []
    for y in range(1, 191):
        for x in range(1, 191):
            i = y * 192 + x
            k = kinds[i]
            if k < 0 or any(kinds[i + dy * 192 + dx] != k for dy in (-1, 0, 1) for dx in (-1, 0, 1)):
                continue
            counts[k] += 1
            if actual[i] != baked[i]:
                failures.append((x, y, k, actual[i], baked[i]))
    print(label, "exact ramp interiors", counts, "mismatch", len(failures), flush=True)
    assert all(count > 10 for count in counts[:count]) and counts[-1] > 1000, (label, counts)
    assert not failures, (label, failures[:12])


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-gradient-") as tmp:
    folder = Path(tmp)
    call("project_action", action="new", name="uv-gradient", folder=tmp)
    camera = call("create_object", type="camera", name="camera")["save_id"]
    shape = call("create_object", type="cube", name="gradient", values={"POS_Z": 8})["save_id"]
    ordinary = call("create_object", type="cube", name="ordinary",
                    values={"POS_Y": 22, "POS_Z": 8, "RGB_MUL": "#00FF00"})["save_id"]
    call("camera_look_at", save_id=camera, pos=[-65, 0, 8], target=[0, 0, 8])
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_playback", marker=0, playing=False)
    modes = ("standard", "realistic")
    for cutout in (False, True):
        if cutout:
            call("set_timeline_values", save_id=shape, values={"METALLIC": .7, "ROUGHNESS": .3})
            call("create_object", type="point_light", name="point",
                 values={"POS_X": -30, "POS_Y": -35, "POS_Z": 50, "LIGHT_STRENGTH": 3, "LIGHT_RANGE": 180})
            call("create_object", type="spot_light", name="spot",
                 values={"POS_X": -45, "POS_Y": 25, "POS_Z": 40, "ROT_X": 32, "ROT_Z": 119,
                         "LIGHT_STRENGTH": 2, "LIGHT_RANGE": 180})
        resources = {}
        for axis in (None, "u", "v"):
            path = folder / f"gradient-{int(cutout)}-{axis or 'white'}.png"
            png(path, axis, cutout)
            result = call("import_asset", type="texture", path=str(path))
            assert result["ready"], result
            resources[axis] = result["save_id"]
        call("set_shader_graph", save_id=shape, graph=None)
        call("bind_resource", save_id=shape, slot="texture", resource_save_id=resources[None])
        original = {mode: render(camera, mode) for mode in modes}
        bands = {mode: [] for mode in modes}
        for k in range(STEPS):
            call("set_shader_graph", save_id=shape, graph=uniform(ramp(k)))
            for mode in modes:
                bands[mode].append(render(camera, mode))
        call("set_shader_graph", save_id=shape, graph=None)
        assert {mode: render(camera, mode) for mode in modes} == original
        axis_images = {}
        for axis in ("u", "v"):
            call("set_shader_graph", save_id=shape, graph=None)
            call("bind_resource", save_id=shape, slot="texture", resource_save_id=resources[axis])
            baked = {mode: render(camera, mode) for mode in modes}
            call("bind_resource", save_id=shape, slot="texture", resource_save_id=resources[None])
            assert {mode: render(camera, mode) for mode in modes} == original
            call("select_timelines", save_ids=[ordinary])
            graph = gradient(axis)
            active = call("set_shader_graph", save_id=shape, graph=graph)
            assert active["graph"] == graph and active["outputs"]["tint"] == {
                "type": "uv_gradient", "axis": axis, "steps": STEPS,
                "low": [v / 255 for v in LOW], "high": [v / 255 for v in HIGH]}, active
            assert call("get_app_state")["selected_save_ids"] == [ordinary]
            spatial = {mode: render(camera, mode) for mode in modes}
            for mode in modes:
                compare(baked[mode], spatial[mode], bands[mode], (cutout, axis, mode))
            assert {mode: render(camera, mode) for mode in modes} == spatial
            call("history_action", action="undo")
            assert call("get_shader_graph", save_id=shape)["graph"] is None
            assert {mode: render(camera, mode) for mode in modes} == original
            call("history_action", action="redo")
            assert call("get_shader_graph", save_id=shape) == active
            assert {mode: render(camera, mode) for mode in modes} == spatial
            axis_images[axis] = spatial
        assert all(axis_images["u"][mode] != axis_images["v"][mode] for mode in modes)
        stripe_images={}
        unaligned_stripe_images={}
        stripe_cells=4 if cutout else 3
        for axis in ("u","v"):
            def stripes(cells):
                return {"version":8,"nodes":[
                    {"id":1,"op":"color","value":[v/255 for v in LOW]},
                    {"id":2,"op":"color","value":[v/255 for v in HIGH]},
                    {"id":3,"op":"uv_stripes","axis":axis,"cells":cells,"inputs":[1,2]}],"outputs":{"tint":3}}
            path=folder/f"stripes-{int(cutout)}-{axis}.png"
            png(path,axis,cutout,stripe_cells)
            resource=call("import_asset",type="texture",path=str(path))
            assert resource["ready"]
            call("set_shader_graph",save_id=shape,graph=None)
            call("bind_resource",save_id=shape,slot="texture",resource_save_id=resource["save_id"])
            baked={mode:render(camera,mode) for mode in modes}
            call("bind_resource",save_id=shape,slot="texture",resource_save_id=resources[None])
            assert {mode:render(camera,mode) for mode in modes}==original
            one=stripes(1)
            call("set_shader_graph",save_id=shape,graph=gradient(axis,2))
            two_step={mode:render(camera,mode) for mode in modes}
            call("set_shader_graph",save_id=shape,graph=one)
            assert {mode:render(camera,mode) for mode in modes}==two_step
            stripe=stripes(stripe_cells)
            result=call("set_shader_graph",save_id=shape,graph=stripe)
            assert result["graph"]==stripe and result["outputs"]["tint"]=={
                "type":"uv_stripes","axis":axis,"cells":stripe_cells,"low":[v/255 for v in LOW],"high":[v/255 for v in HIGH]}
            spatial={mode:render(camera,mode) for mode in modes}
            for mode in modes:
                compare(baked[mode],spatial[mode],[bands[mode][0],bands[mode][-1]],("stripe",cutout,axis,mode))
            assert all(spatial[mode]!=two_step[mode] for mode in modes)
            call("history_action",action="undo")
            assert call("get_shader_graph",save_id=shape)["graph"]==one
            assert {mode:render(camera,mode) for mode in modes}==two_step
            call("history_action",action="redo")
            assert call("get_shader_graph",save_id=shape)==result
            assert {mode:render(camera,mode) for mode in modes}==spatial
            stripe_images[axis]=spatial
            if cutout and axis=="v":
                saved8=call("project_action",action="save")
                stable=call("get_app_state")
                for invalid in (stripes(0),stripes(65),dict(stripe,version=7),
                    dict(stripe,nodes=stripe["nodes"]+[{"id":4,"op":"red","inputs":[3]}],
                         outputs={"tint":3,"roughness":4})):
                    call("set_shader_graph",save_id=shape,graph=invalid,error=True)
                    assert call("get_shader_graph",save_id=shape)==result and call("get_app_state")==stable
                call("project_action",action="open",path=saved8["path"])
                assert call("get_shader_graph",save_id=shape)==result
                assert {mode:render(camera,mode) for mode in modes}==spatial
                snap=folder/"stripes.migraph"
                assert call("export_shader_graph",save_id=shape,output_path=str(snap))["version"]==8
                assert json.loads(snap.read_bytes())==stripe
                previous=call("get_shader_graph",save_id=ordinary)
                imported=call("import_shader_graph",save_id=ordinary,path=str(snap))
                assert imported.pop("changed") and imported==dict(result,save_id=ordinary)
                call("history_action",action="undo")
                assert call("get_shader_graph",save_id=ordinary)==previous
            if cutout:
                three=stripes(3)
                call("set_shader_graph",save_id=shape,graph=three)
                unaligned={mode:render(camera,mode) for mode in modes}
                for mode in modes:
                    assert [p[3] for p in unaligned[mode]]==[p[3] for p in spatial[mode]]
                    assert unaligned[mode]!=spatial[mode] and unaligned[mode]!=two_step[mode]
                unaligned_stripe_images[axis]=unaligned
                call("history_action",action="undo")
                assert call("get_shader_graph",save_id=shape)["graph"]==stripe
                assert {mode:render(camera,mode) for mode in modes}==spatial
                call("history_action",action="redo")
                assert call("get_shader_graph",save_id=shape)["graph"]==three
                assert {mode:render(camera,mode) for mode in modes}==unaligned
                call("history_action",action="undo")
                assert call("get_shader_graph",save_id=shape)["graph"]==stripe
                assert {mode:render(camera,mode) for mode in modes}==spatial
        assert all(stripe_images["u"][mode]!=stripe_images["v"][mode] for mode in modes)
        if cutout:
            assert all(unaligned_stripe_images["u"][mode]!=unaligned_stripe_images["v"][mode] for mode in modes)
        assert call("set_shader_graph",save_id=shape,graph=graph)==active
        assert {mode:render(camera,mode) for mode in modes}==axis_images["v"]

    saved = call("project_action", action="save")
    assert saved["saved"]
    native = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert json.loads(records[shape]["material_graph"]) == graph and "material_graph" not in records[ordinary]
    for bad in (gradient("bad"), gradient("v", 1), gradient("v", 257), dict(graph, version=3)):
        call("set_shader_graph", save_id=shape, graph=bad, error=True)
    bad = dict(graph, nodes=graph["nodes"] + [{"id": 4, "op": "one_minus", "inputs": [3]}], outputs={"tint": 4})
    call("set_shader_graph", save_id=shape, graph=bad, error=True)
    bad = dict(graph, nodes=graph["nodes"] + [{"id": 4, "op": "uv_checker", "cells": 2}])
    call("set_shader_graph", save_id=shape, graph=bad, error=True)
    assert call("set_shader_graph", save_id=shape, graph=graph) == active
    assert not call("get_app_state")["project_changed"]
    call("project_action", action="open", path=saved["path"])
    assert call("get_shader_graph", save_id=shape) == active
    assert {mode: render(camera, mode) for mode in modes} == axis_images["v"]
    dense = gradient("v", 256)
    assert call("set_shader_graph", save_id=shape, graph=dense)["graph"] == dense
    assert all(render(camera, mode) != axis_images["v"][mode] for mode in modes)
    call("history_action", action="undo")
    assert {mode: render(camera, mode) for mode in modes} == axis_images["v"]
    copy_id = call("duplicate_timeline", save_id=shape)["save_id"]
    assert call("get_shader_graph", save_id=copy_id)["graph"] == graph
    call("set_shader_graph", save_id=copy_id, graph=None)
    assert call("get_shader_graph", save_id=shape)["graph"] == graph

print("UV stripes V8 native U/V repeated tint, exact one-cell ramp parity, baked interiors, alpha, lighting and reuse passed")
print("UV gradient native U/V RGB ramp, alpha, lighting, history, exact reload and duplicate")
