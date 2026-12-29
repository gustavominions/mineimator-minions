import argparse
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib


parser = argparse.ArgumentParser(description="resource persistence regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if error:
        return result
    return json.loads(result["content"][0]["text"])


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)


def texture(blue=127):
    pixels = b"".join(b"\0" + b"".join(bytes((x * 16, y * 16, blue, 255)) for x in range(16)) for y in range(16))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-resource-") as tmp:
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="resource-test", folder=str(project))
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    assert saved["saved"] and not call("get_app_state")["project_changed"]

    external = root / "source.png"
    png = texture()
    external.write_bytes(png)
    resource = call("import_asset", path=str(external), type="texture")
    sid = resource["save_id"]
    copied = project / resource["filename"]
    assert copied.read_bytes() == png
    assert call("get_app_state")["project_changed"], "imported texture did not mark project dirty"
    assert any(x["save_id"] == sid for x in call("list_resources")["resources"])

    saved = call("project_action", action="save")
    assert saved["saved"] and not call("get_app_state")["project_changed"]
    document = json.loads(scene.read_text(encoding="utf-8"))
    matches = [x for x in document["resources"] if x["id"] == sid]
    assert len(matches) == 1 and matches[0]["filename"] == resource["filename"], matches
    assert call("project_action", action="open", path=str(scene))["loaded"]
    entries = [x for x in call("list_resources")["resources"] if x["save_id"] == sid]
    assert len(entries) == 1 and entries[0]["filename"] == resource["filename"], entries
    assert copied.read_bytes() == png
    original = scene.read_bytes()
    cube = call("create_object", type="cube", name="copy-state")["save_id"]
    assert call("get_app_state")["project_changed"]
    invalid_folder = root / "invalid-name-folder"
    failure = call("project_action", action="new", name=123, folder=str(invalid_folder), error=True)
    assert "Project name must be a string" in failure["content"][0]["text"], failure
    assert not invalid_folder.exists()
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == scene, app
    assert call("get_timeline", save_id=cube)["name"] == "copy-state"
    assert scene.read_bytes() == original and copied.read_bytes() == png

    failure = call("project_action", action="new", name="invalid-folder-type", folder=[], error=True)
    assert "Project folder must be a string" in failure["content"][0]["text"], failure
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == scene, app
    assert call("get_timeline", save_id=cube)["name"] == "copy-state"
    assert scene.read_bytes() == original and copied.read_bytes() == png

    blocked = root / "not-a-folder"
    blocked.write_bytes(b"disposable file")
    failure = call("project_action", action="new", name="invalid-folder", folder=str(blocked), error=True)
    assert "Could not create project folder" in failure["content"][0]["text"], failure
    assert blocked.read_bytes() == b"disposable file"
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == scene, app
    assert call("get_timeline", save_id=cube)["name"] == "copy-state"
    assert scene.read_bytes() == original and copied.read_bytes() == png

    failure = call("project_action", action="new", name="resource-test", folder=str(project), error=True)
    assert "Project file already exists" in failure["content"][0]["text"], failure
    assert scene.read_bytes() == original and copied.read_bytes() == png
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == scene, app
    assert call("get_timeline", save_id=cube)["name"] == "copy-state"
    prepared = root / "prepared"
    prepared.mkdir()
    prepared_project = prepared / "prepared.miproject"
    failure = call("project_action", action="save", path=str(prepared_project), error=True)
    assert resource["filename"] in failure["content"][0]["text"] and "save_as" in failure["content"][0]["text"], failure
    assert not prepared_project.exists()
    assert scene.read_bytes() == original and copied.read_bytes() == png
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == scene, app

    (prepared / resource["filename"]).write_bytes(png)
    result = call("project_action", action="save", path=str(prepared_project))
    assert result["saved"] and prepared_project.is_file(), result
    prepared_data = json.loads(prepared_project.read_text(encoding="utf-8"))
    prepared_entries = [x for x in prepared_data["resources"] if x["id"] == sid]
    assert len(prepared_entries) == 1 and prepared_entries[0]["filename"] == resource["filename"], prepared_entries
    assert (prepared / resource["filename"]).read_bytes() == png
    assert scene.read_bytes() == original and copied.read_bytes() == png
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == scene, app
    clone = root / "copy"
    result = call("project_action", action="save_as", name="resource-copy", folder=str(clone))
    assert result["saved"]
    clone_project = Path(result["path"])
    assert clone_project.parent == clone and clone_project.is_file()
    assert (clone / resource["filename"]).read_bytes() == png
    assert scene.read_bytes() == original and copied.read_bytes() == png
    app = call("get_app_state")
    assert Path(app["project_file"]) == clone_project and not app["project_changed"]
    assert app["project_name"] == "resource-copy"
    cloned_data = clone_project.read_bytes()
    call("project_action", action="save_as", name="overwrite", folder=str(clone), error=True)
    assert clone_project.read_bytes() == cloned_data
    assert call("get_app_state") == app

    assert call("project_action", action="open", path=str(clone_project))["loaded"]
    entries = [x for x in call("list_resources")["resources"] if x["save_id"] == sid]
    assert len(entries) == 1 and entries[0]["filename"] == resource["filename"], entries
    assert (clone / resource["filename"]).read_bytes() == png
    assert scene.read_bytes() == original and copied.read_bytes() == png
    blank = root / "blank"
    blank.mkdir()
    call("project_action", action="new", name="blank", folder=str(blank))
    saved = call("project_action", action="save")
    blank_scene = Path(saved["path"])
    blank_data = blank_scene.read_bytes()
    blank_folder = root / "blank-copy"
    blank_folder.mkdir()
    blank_copy = blank_folder / "blank-copy.miproject"
    result = call("project_action", action="save", path=str(blank_copy))
    assert result["saved"] and blank_copy.is_file(), result
    assert not json.loads(blank_copy.read_text(encoding="utf-8")).get("resources", [])
    assert blank_scene.read_bytes() == blank_data
    assert Path(call("get_app_state")["project_file"]) == blank_scene
    collision = root / "texture-collision"
    call("project_action", action="new", name="collision-test", folder=str(collision))
    old_texture = collision / external.name
    old_png = texture(31)
    old_texture.write_bytes(old_png)
    occupied_suffix = collision / "source (2).png"
    occupied_png = texture(63)
    occupied_suffix.write_bytes(occupied_png)
    imported = call("import_asset", path=str(external), type="texture")
    imported_texture = collision / imported["filename"]
    assert imported_texture not in (old_texture, occupied_suffix), imported
    assert imported_texture.read_bytes() == png
    assert old_texture.read_bytes() == old_png and occupied_suffix.read_bytes() == occupied_png
    assert external.read_bytes() == png
    local = call("import_asset", path=str(old_texture), type="texture")
    assert local["filename"] == old_texture.name, local
    assert old_texture.read_bytes() == old_png
    saved = call("project_action", action="save")
    collision_scene = Path(saved["path"])
    assert saved["saved"]
    saved_resources = json.loads(collision_scene.read_text(encoding="utf-8"))["resources"]
    assert {x["filename"] for x in saved_resources} == {imported["filename"], local["filename"]}, saved_resources
    assert call("project_action", action="open", path=str(collision_scene))["loaded"]
    current = {x["filename"]: x for x in call("list_resources")["resources"]}
    assert current[imported["filename"]]["ready"] and current[local["filename"]]["ready"], current
    assert imported_texture.read_bytes() == png and old_texture.read_bytes() == old_png
    assert occupied_suffix.read_bytes() == occupied_png and external.read_bytes() == png
    print("texture name collision and local same-file import verified")
    app = call("project_action", action="new", name="untitled without folder")
    assert app["project_folder"] == "" and app["project_file"] == "", app
    print("asset import, project dirty state, validated project creation, copies, and Save As verified")

with tempfile.TemporaryDirectory(prefix="minions-repeat-") as tmp:
    call("project_action", action="new", name="repeat-test", folder=tmp)
    assert call("project_action", action="save")["saved"]
    initial = call("get_app_state")
    assert initial["timeline_repeat_mode"] == "off" and not initial["project_changed"], initial
    previous = "off"
    for mode, expected in (("off", (False, False)), ("repeat", (True, False)),
                           ("seamless", (False, True))):
        changed = previous != mode
        state = call("set_playback", repeat=mode, playing=False)
        assert state["timeline_repeat_mode"] == mode and state["project_changed"] == changed, state
        state = call("set_playback", repeat=mode)
        assert state["timeline_repeat_mode"] == mode and state["project_changed"] == changed, state
        saved = call("project_action", action="save")
        assert saved["saved"], saved
        scene = Path(saved["path"])
        timeline = json.loads(scene.read_text(encoding="utf-8"))["project"]["timeline"]
        assert (timeline["repeat"], timeline["seamless_repeat"]) == expected, timeline
        state = call("set_playback", repeat=mode)
        assert state["timeline_repeat_mode"] == mode and not state["project_changed"], state
        previous = mode
    assert call("project_action", action="open", path=str(scene))["loaded"]
    state = call("get_app_state")
    assert state["timeline_repeat_mode"] == "seamless" and not state["project_changed"], state
    state = call("set_playback", repeat="off")
    assert state["timeline_repeat_mode"] == "off" and state["project_changed"], state
    assert call("project_action", action="save")["saved"]
    timeline = json.loads(scene.read_text(encoding="utf-8"))["project"]["timeline"]
    assert (timeline["repeat"], timeline["seamless_repeat"]) == (False, False), timeline
    assert call("project_action", action="open", path=str(scene))["loaded"]
    state = call("get_app_state")
    assert state["timeline_repeat_mode"] == "off" and not state["project_changed"], state
    print("native timeline repeat flags, dirty state, no-op and persistence verified")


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
    assert (width, height) == (16, 16) and depth == 8 and (compression, filtering, interlace) == (0, 0, 0), header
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


with tempfile.TemporaryDirectory(prefix="minions-model-copy-") as tmp:
    root = Path(tmp)
    project = root / "source"
    call("project_action", action="new", name="models", folder=str(project))
    call("project_action", action="save")
    model = project / "custom.json"
    model.write_text(json.dumps({
        "textures": {"all": "block/local_custom"},
        "elements": [{"from": [0, 0, 0], "to": [16, 16, 16],
                      "faces": {face: {"texture": "#all"} for face in
                                ("down", "up", "north", "south", "west", "east")}}],
    }), encoding="utf-8")
    sidecar = project / "custom/block/local_custom.png"
    sidecar.parent.mkdir(parents=True)
    png = texture(201)
    sidecar.write_bytes(png)
    original_model = model.read_bytes()
    expected_pixels = png_rgba(png)
    resource = call("import_asset", path=str(model), type="model")
    assert resource["filename"] == model.name and resource["ready"], resource
    assert model.read_bytes() == original_model, "model changed during import"
    imported_png = sidecar.read_bytes()
    assert png_rgba(imported_png) == expected_pixels, "sidecar pixels changed during import"
    print("model sidecar after import: original bytes", imported_png == png, len(imported_png))
    saved = call("project_action", action="save")
    assert saved["saved"], saved
    source_project = Path(saved["path"])
    saved_png = sidecar.read_bytes()
    assert png_rgba(saved_png) == expected_pixels, "sidecar pixels changed during active save"
    assert model.read_bytes() == original_model, "model changed during active save"
    print("model sidecar after active save: original/import bytes", saved_png == png, saved_png == imported_png, len(saved_png))
    original = source_project.read_bytes()
    model_bytes = model.read_bytes()
    def unchanged_source():
        assert model.read_bytes() == model_bytes, "source model changed after active save"
        assert sidecar.read_bytes() == saved_png, "source sidecar changed after active save"
        assert source_project.read_bytes() == original, "source project changed after active save"
    state = call("get_app_state")
    clone = root / "clone"
    clone.mkdir()
    clone_model = clone / model.name
    clone_model.write_bytes(model_bytes)
    clone_project = clone / "copy.miproject"
    failure = call("project_action", action="save", path=str(clone_project), error=True)
    assert "custom/block/local_custom.png" in failure["content"][0]["text"], failure
    assert not clone_project.exists()
    unchanged_source()
    clone_texture = clone / "custom/block/local_custom.png"
    clone_texture.parent.mkdir(parents=True)
    wrong = texture(13)
    clone_texture.write_bytes(wrong)
    failure = call("project_action", action="save", path=str(clone_project), error=True)
    assert "custom/block/local_custom.png" in failure["content"][0]["text"], failure
    assert not clone_project.exists() and clone_texture.read_bytes() == wrong
    assert call("get_app_state") == state
    unchanged_source()
    clone_texture.write_bytes(saved_png)
    saved = call("project_action", action="save", path=str(clone_project))
    assert saved["saved"] and clone_project.is_file()
    assert call("get_app_state") == state
    assert clone_model.read_bytes() == model_bytes and clone_texture.read_bytes() == saved_png
    unchanged_source()
    assert call("project_action", action="open", path=str(clone_project))["loaded"]
    entries = [r for r in call("list_resources")["resources"] if r["filename"] == model.name]
    assert len(entries) == 1 and entries[0]["ready"], entries
    assert clone_texture.read_bytes() == saved_png
    unchanged_source()
    print("external project copy requires matching block-model textures")


def synthetic_wav(seed):
    samples = bytearray()
    for _ in range(8000):
        seed = (seed * 1664525 + 1013904223) & 0xffffffff
        samples.extend(struct.pack("<h", ((seed >> 16) & 4095) - 2048))
    fmt = struct.pack("<HHIIHH", 1, 1, 16000, 32000, 2, 16)
    body = b"WAVEfmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(samples)) + samples
    return b"RIFF" + struct.pack("<I", len(body)) + body


with tempfile.TemporaryDirectory(prefix="minions-sound-collision-") as tmp:
    import time
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="sound-collision", folder=str(project))
    assert call("project_action", action="save")["saved"]
    external = root / "effect.wav"
    old = project / external.name
    occupied = project / "effect (2).wav"
    external_wav, old_wav, occupied_wav = (synthetic_wav(seed) for seed in (1, 2, 3))
    assert len({external_wav, old_wav, occupied_wav}) == 3
    external.write_bytes(external_wav)
    old.write_bytes(old_wav)
    occupied.write_bytes(occupied_wav)

    def wait_sound(filename, project_file):
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            app = call("get_app_state")
            if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve() == project_file.resolve():
                entries = call("list_resources")["resources"]
                matches = [entry for entry in entries if entry["filename"] == filename]
                if len(matches) == 1 and matches[0]["ready"]:
                    return matches[0]
            time.sleep(.25)
        raise AssertionError(("sound did not become ready", filename, project_file))

    imported = call("import_asset", path=str(external), type="sound")
    clone = project / imported["filename"]
    scene = Path(call("get_app_state")["project_file"])
    sound = wait_sound(imported["filename"], scene)
    assert sound["save_id"] == imported["save_id"], sound
    assert old.read_bytes() == old_wav, "untracked project sound was overwritten"
    assert occupied.read_bytes() == occupied_wav
    assert external.read_bytes() == external_wav
    assert clone == project / "effect (3).wav", imported
    assert clone.read_bytes() == external_wav
    local = call("import_asset", path=str(old), type="sound")
    assert local["filename"] == old.name, local
    assert old.read_bytes() == old_wav and occupied.read_bytes() == occupied_wav
    assert wait_sound(local["filename"], scene)["save_id"] == local["save_id"]
    assert call("project_action", action="save")["saved"]
    resources = json.loads(scene.read_text(encoding="utf-8"))["resources"]
    assert {r["filename"] for r in resources} == {old.name, clone.name}, resources
    assert call("project_action", action="open", path=str(scene))["loaded"]
    for name in (old.name, clone.name):
        assert wait_sound(name, scene)["type_id"] == sound["type_id"]
    assert old.read_bytes() == old_wav and occupied.read_bytes() == occupied_wav
    assert clone.read_bytes() == external_wav and external.read_bytes() == external_wav
    print("sound import preserves occupied filenames and local same-file audio")
