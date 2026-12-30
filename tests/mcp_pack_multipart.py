import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import uuid
import zipfile
import zlib


parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--packs-directory", type=Path)
opts = parser.parse_args()
if os.name == "nt" and opts.packs_directory is None:
    parser.error("--packs-directory is required on Windows")
packs_directory = opts.packs_directory or Path.home() / "Mine-imator" / "Packs"
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, raw=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(url, data=json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return result if raw else json.loads(result["content"][0]["text"])


def png_rgba(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    header = None
    compressed = bytearray()
    palette = b""
    transparency = b""
    while pos < len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        assert len(body) == length and zlib.crc32(kind + body) & 0xffffffff == struct.unpack_from(">I", data, pos + 8 + length)[0]
        pos += length + 12
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            compressed.extend(body)
        elif kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            transparency = body
        elif kind == b"IEND":
            break
    assert header is not None and pos == len(data)
    width, height, depth, color, compression, filtering, interlace = header
    assert (width, height) == (96, 64) and depth == 8 and (compression, filtering, interlace) == (0, 0, 0), header
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    previous = bytearray(stride)
    rgba = bytearray()
    for y in range(height):
        start = y * (stride + 1)
        mode = raw[start]
        assert 0 <= mode <= 4, mode
        row = bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if mode == 1:
                row[x] = (row[x] + a) & 255
            elif mode == 2:
                row[x] = (row[x] + b) & 255
            elif mode == 3:
                row[x] = (row[x] + ((a + b) // 2)) & 255
            elif mode == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[x] = (row[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        for x in range(0, stride, channels):
            value = row[x:x + channels]
            if color == 6:
                rgba.extend(value)
            elif color == 2:
                alpha = 0 if transparency and tuple(value) == struct.unpack(">HHH", transparency) else 255
                rgba.extend(value + bytes((alpha,)))
            elif color == 3:
                index = value[0]
                assert index * 3 + 3 <= len(palette)
                rgba.extend(palette[index * 3:index * 3 + 3])
                rgba.append(transparency[index] if index < len(transparency) else 255)
            elif color == 4:
                gray, alpha = value
                rgba.extend((gray, gray, gray, alpha))
            else:
                gray = value[0]
                alpha = 0 if transparency and gray == struct.unpack(">H", transparency)[0] else 255
                rgba.extend((gray, gray, gray, alpha))
        previous = row
    return bytes(rgba)



def render(path, camera):
    result = call("render_camera_frame", raw=True, camera_save_id=camera, renderer="quick",
                  frame=0, width=96, height=64, remove_background=True, save_path=str(path))
    png = base64.b64decode(result["content"][1]["data"], validate=True)
    assert png == path.read_bytes()
    pixels = png_rgba(png)
    visible = sum(pixels[i] != 0 for i in range(3, len(pixels), 4))
    assert 20 < visible < 96 * 64, ("model not visible", visible)
    return png


def model(start, end):
    faces = {name: {"texture": "#all", "uv": [0, 0, 16, 16]}
             for name in ("north", "south", "east", "west", "up", "down")}
    return {"textures": {"all": "minecraft:block/stone"},
            "elements": [{"from": start, "to": end, "faces": faces}]}


def wait_ready(scene, filename=None):
    deadline = time.monotonic() + 120
    last = None
    while time.monotonic() < deadline:
        state = call("get_app_state")
        if state["assets_ready"] and not state["window_state"] and Path(state["project_file"]).resolve() == scene.resolve():
            if filename is None:
                return None
            entries = call("list_resources")["resources"]
            matches = [r for r in entries if r["filename"] == filename]
            last = matches
            if len(matches) == 1 and matches[0]["ready"]:
                return matches[0]["save_id"]
        time.sleep(0.25)
    raise AssertionError(("pack did not become ready", str(scene), filename, last))


def block_entry(document, block):
    rows = [t for t in document["timelines"] if t["id"] == block]
    assert len(rows) == 1 and isinstance(rows[0].get("block"), dict) and "tex" in rows[0]["block"], rows
    return rows[0]["block"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-multipart-") as tmp:
    root = Path(tmp)
    source_model = model([3, 2, 2], [10, 8, 13])
    matched_model = model([1, 3, 4], [15, 13, 9])
    bad = {"apply": {"model": "minecraft:block/stone"}}
    matched = {"apply": {"model": "minecraft:block/minions_matched"}}
    impossible = [
        {"when": {"minions_missing_property": "not_a_state"}, **bad},
        {"when": {"OR": [{"minions_missing_property": "not_a_state"}]}, **bad},
        {"when": {"AND": [{"minions_missing_property": "not_a_state"}]}, **bad},
    ]
    cases = {
        "vanilla": None,
        "model-only": False,
        "matched-reference": {"variants": {"": {"model": "minecraft:block/minions_matched"}}},
        "matched": {"multipart": [*impossible, matched]},
        "unmatched": {"multipart": impossible},
    }
    pictures = {}
    shared_paths = []
    try:
        for label, state in cases.items():
            project = root / label
            call("project_action", action="new", name="multipart", folder=str(project))
            scene = project / "multipart.miproject"
            camera = call("create_object", type="camera", name="multipart camera")["save_id"]
            block = call("create_object", type="block", block_name="stone", name="multipart block",
                         values={"SCA_X": 4, "SCA_Y": 4, "SCA_Z": 4})["save_id"]
            call("camera_look_at", save_id=camera, pos=[65, -130, 54], target=[0, 0, 10])
            call("set_environment", sky_clouds_show=False, ground_show=False)
            call("set_playback", marker=0, playing=False)
            filename = sid = None
            if state is not None:
                pack = root / ("multipart-" + uuid.uuid4().hex + ".zip")
                with zipfile.ZipFile(pack, "w", compression=zipfile.ZIP_DEFLATED) as archive:
                    archive.writestr("pack.mcmeta", json.dumps({"pack": {"pack_format": 5, "description": "multipart fixture"}}))
                    archive.writestr("assets/minecraft/models/block/stone.json", json.dumps(source_model))
                    archive.writestr("assets/minecraft/models/block/minions_matched.json", json.dumps(matched_model))
                    if state is not False:
                        archive.writestr("assets/minecraft/blockstates/stone.json", json.dumps(state))
                original_pack = pack.read_bytes()
                resource = call("import_asset", path=str(pack), type="pack")
                filename = resource["filename"]
                sid = wait_ready(scene, filename)
                assert sid == resource["save_id"]
                shared = packs_directory / filename
                shared_paths.append(shared)
                assert (project / filename).read_bytes() == original_pack == shared.read_bytes()
            assert call("project_action", action="save")["saved"]
            if sid:
                document = json.loads(scene.read_bytes())
                block_entry(document, block)["tex"] = sid
                document["project"]["pack"] = sid
                scene.write_text(json.dumps(document), encoding="utf-8")
                assert call("project_action", action="open", path=str(scene))["loaded"]
                sid = wait_ready(scene, filename)
            reference = render(root / (label + ".png"), camera)
            assert call("project_action", action="save")["saved"]
            persisted = scene.read_bytes()
            if sid:
                persisted_doc = json.loads(persisted)
                assert block_entry(persisted_doc, block)["tex"] == sid
                assert persisted_doc["project"]["pack"] == sid
            assert call("project_action", action="open", path=str(scene))["loaded"]
            reopened_sid = wait_ready(scene, filename)
            if sid:
                assert reopened_sid == sid
                assert pack.read_bytes() == original_pack == (project / filename).read_bytes() == shared.read_bytes()
            assert render(root / (label + "-reopened.png"), camera) == reference, label
            assert scene.read_bytes() == persisted
            pictures[label] = reference
            print(f"native multipart {label} png sha256 {hashlib.sha256(reference).hexdigest()}", flush=True)
            if label == "matched":
                assert pictures["model-only"] != pictures["vanilla"], "model override control did not render"
                assert pictures["matched-reference"] != pictures["model-only"], "matched override control not distinct"
                assert pictures["matched"] == pictures["matched-reference"], "matching multipart case changed"
                print("native multipart model-only, matched cases and exact pack reopen controls passed", flush=True)
        if pictures["unmatched"] == pictures["vanilla"] and pictures["unmatched"] != pictures["model-only"]:
            raise AssertionError("native unmatched multipart discarded custom model override")
        assert pictures["unmatched"] == pictures["model-only"], "unmatched multipart differs from bundled-state model override"
        print("native unmatched multipart preserves custom model override and exact rendered reopen", flush=True)
    finally:
        call("project_action", action="new", name="multipart-teardown")
        for shared in shared_paths:
            shared.unlink()
