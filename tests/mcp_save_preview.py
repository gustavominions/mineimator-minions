import argparse
import base64
import json
from pathlib import Path
import struct
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="save and preview regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if raw or error:
        return result
    return json.loads(result["content"][0]["text"])


def call_batch(*calls, raw=False):
    global rid
    requests = []
    for name, args in calls:
        rid += 1
        requests.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                         "params": {"name": name, "arguments": args}})
    req = urllib.request.Request(url, json.dumps(requests).encode(),
                                 headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        replies = json.load(response)
    assert isinstance(replies, list) and len(replies) == len(requests), replies
    by_id = {reply["id"]: reply for reply in replies}
    results = []
    for request in requests:
        reply = by_id[request["id"]]
        assert "error" not in reply, reply
        result = reply["result"]
        assert not result.get("isError", False), (request, result)
        results.append(result if raw else json.loads(result["content"][0]["text"]))
    return results


def assert_pose(state, x):
    expected = [x, 0, 0]
    assert all(abs(a - b) < 1e-6 for a, b in zip(state["world_pos"], expected)) and len(state["world_pos"]) == 3, state
    assert abs(state["values"].get("POS_X", 0) - x) < 1e-6, state


def preview(path, camera, **kwargs):
    result = call("render_camera_frame", camera_save_id=camera, width=96, height=64,
                  save_path=str(path), raw=True, **kwargs)
    meta = json.loads(result["content"][0]["text"])
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image == path.read_bytes()
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a"))
    assert struct.unpack(">II", image[16:24]) == (96, 64), meta
    return meta


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-mcp-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="save-preview", folder=tmp)
    cam = call("create_object", type="camera", name="preview camera")["save_id"]
    cube = call("create_object", type="cube", name="preview cube")["save_id"]
    poses = call_batch(
        ("set_playback", {"marker": 0, "playing": False}),
        ("add_keyframe", {"save_id": cube, "frame": 0, "values": {"POS_X": 0, "TRANSITION": "linear"}}),
        ("add_keyframe", {"save_id": cube, "frame": 10, "values": {"POS_X": 20}}),
        ("set_playback", {"marker": 0}),
        ("get_timeline", {"save_id": cube}),
        ("set_playback", {"marker": 5}),
        ("get_timeline", {"save_id": cube}),
        ("set_playback", {"marker": 10}),
        ("get_timeline", {"save_id": cube}),
        ("set_playback", {"marker": 0}),
        ("get_timeline", {"save_id": cube}),
    )
    for index, marker, x in ((4, 0, 0), (6, 5, 10), (8, 10, 20), (10, 0, 0)):
        assert poses[index - 1]["timeline_marker"] == marker, poses[index - 1]
        assert_pose(poses[index], x)
    app = call("get_app_state")
    assert app["project_changed"]
    failure = call("project_action", action="save", path=str(root / "missing" / "scene.miproject"), error=True)
    assert call("get_app_state")["project_changed"], failure
    saved = call("project_action", action="save")
    path = Path(saved["path"])
    assert saved["saved"] and path.is_file() and path.parent == root, saved
    saved_data = path.read_bytes()
    assert saved_data.startswith(b"{")
    assert not call("get_app_state")["project_changed"]
    call("rename_timeline", save_id=cube, new_name="renamed cube")
    call("project_action", action="save", path=str(root), error=True)
    assert path.read_bytes() == saved_data
    assert call("get_app_state")["project_changed"]

    alias = root / "copy.miproject"
    copy = call("project_action", action="save", path=str(alias))
    assert copy["saved"] and alias.is_file(), copy
    assert alias.read_bytes() != saved_data
    json.loads(alias.read_text(encoding="utf-8"))
    assert path.read_bytes() == saved_data
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == path, app
    call("project_action", action="save", path=str(root / "missing" / "copy.miproject"), error=True)
    assert path.read_bytes() == saved_data and call("get_app_state")["project_changed"]
    normalized = str(path.parent) + "/./" + path.name
    saved = call("project_action", action="save", path=normalized)
    assert saved["saved"] and not call("get_app_state")["project_changed"], saved
    assert path.read_bytes() != saved_data and Path(call("get_app_state")["project_file"]) == path

    app = call("get_app_state")
    cube_state = call("get_timeline", save_id=cube)
    assert app["timeline_marker"] == 0
    assert_pose(cube_state, 0)

    def assert_restored():
        assert call("get_app_state") == app
        actual = call("get_timeline", save_id=cube)
        assert_pose(actual, 0)
        assert actual["world_pos"] == cube_state["world_pos"], actual
        assert actual["values"] == cube_state["values"], actual

    out = root / "preview.png"
    meta = preview(out, cam, renderer="quick", frame=10)
    assert meta["frame"] == 10
    assert_restored()

    meta = preview(out, cam, renderer="realistic", frame=10, samples=2)
    assert meta["samples"] == 2, meta
    assert_restored()

    call("render_camera_frame", camera_save_id=cam, renderer="quick", frame=5,
         width=96, height=64, save_path=str(root), error=True)
    assert_restored()
    print("save and preview regression checks passed")

with tempfile.TemporaryDirectory(prefix="minions-mcp-light-") as tmp:
    call("project_action", action="new", name="animated light", folder=tmp)
    cam = call("create_object", type="camera", name="light camera")["save_id"]
    cube = call("create_object", type="cube", name="lit cube",
                values={"SCA_X": 4, "SCA_Y": 4, "SCA_Z": 4})["save_id"]
    parent = call("create_object", type="folder", name="light folder")["save_id"]
    call("camera_look_at", save_id=cam, pos=[0, -220, 130], target=[0, 0, 0])
    call("set_environment", sunlight_strength=0, sunlight_color="#000000",
         ambient_color="#202020", sky_time=90, sky_clouds_show=False, ground_show=False)
    light = call("create_object", type="point_light", name="moving light", parent_save_id=parent, values={
        "POS_X": -60, "POS_Y": -50, "POS_Z": 70,
        "LIGHT_RANGE": 180, "LIGHT_STRENGTH": 2, "LIGHT_COLOR": "#FFFFFF",
    })["save_id"]
    call_batch(
        ("add_keyframe", {"save_id": light, "frame": 0, "values": {"POS_X": -60, "TRANSITION": "linear"}}),
        ("add_keyframe", {"save_id": light, "frame": 10, "values": {"POS_X": 60}}),
        ("set_playback", {"marker": 5, "playing": False}),
    )

    def check_light(state, x):
        assert state["parent_save_id"] == parent, state
        assert len(state["world_pos"]) == 3
        assert all(abs(a-b) < 1e-6 for a,b in zip(state["world_pos"], (x, -50, 70))), state
        assert abs((state["values"].get("POS_X", 0) if x == 0 else state["values"]["POS_X"]) - x) < 1e-6, state

    def render_args(frame):
        return {"camera_save_id": cam, "renderer": "quick", "frame": frame,
                "width": 160, "height": 96}

    def image(response, frame):
        meta = json.loads(response["content"][0]["text"])
        assert meta["frame"] == frame, meta
        assert response["content"][1]["mimeType"] == "image/png"
        data = base64.b64decode(response["content"][1]["data"], validate=True)
        assert data.startswith(bytes.fromhex("89504e470d0a1a0a"))
        assert struct.unpack(">II", data[16:24]) == (160, 96)
        return data

    app = call("get_app_state")
    baseline = call("get_timeline", save_id=light)
    cube_state = call("get_timeline", save_id=cube)
    parent_state = call("get_timeline", save_id=parent)
    assert app["timeline_marker"] == 5
    check_light(baseline, 0)
    frames = (0, 10, 0)
    calls = [("render_camera_frame", render_args(frame)) for frame in frames]
    responses = call_batch(*calls, raw=True)
    images = [image(response, frame) for response, frame in zip(responses, frames)]
    assert call("get_app_state") == app
    restored = call("get_timeline", save_id=light)
    check_light(restored, 0)
    assert restored["world_pos"] == baseline["world_pos"] and restored["values"] == baseline["values"], restored
    assert call("get_timeline", save_id=cube) == cube_state
    assert call("get_timeline", save_id=parent) == parent_state
    assert images[0] == images[2], "repeated frame differs"
    assert images[0] != images[1], "animated light is not visible in quick preview"

    for frame, x, expected in zip((0, 10), (-60, 60), images[:2]):
        pose, response, static = call_batch(
            ("set_playback", {"marker": frame}),
            ("get_timeline", {"save_id": light}),
            ("render_camera_frame", render_args(frame)),
            ("get_timeline", {"save_id": cube}),
            raw=True,
        )[1:]
        check_light(json.loads(pose["content"][0]["text"]), x)
        assert image(response, frame) == expected, "explicit frame depends on original marker"
        assert json.loads(static["content"][0]["text"]) == cube_state
    call("set_playback", marker=5)
    check_light(call("get_timeline", save_id=light), 0)
    print("animated light explicit frame regression passed")

with tempfile.TemporaryDirectory(prefix="minions-map-surface-") as tmp:
    import gzip
    import hashlib
    import time
    import zlib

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


    root = Path(tmp)
    renders = []
    for index, palette in enumerate(((6, 18), (50, 90), None)):
        project = root / f"map-project-{index}"
        call("project_action", action="new", name="map-test", folder=str(project))
        external = root / f"map_{index}.dat"
        colors = bytes(0 if x < 32 and y < 32 else
                       (palette[(x // 32 + y // 32) % 2] if palette else 4 + ((x * 13 + y * 7) % 60))
                       for y in range(128) for x in range(128))
        nbt = (b"\x0a\x00\x00\x0a\x00\x04data\x07\x00\x06colors"
               + struct.pack(">I", len(colors)) + colors + b"\x00\x00")
        external.write_bytes(gzip.compress(nbt, mtime=0))
        original = external.read_bytes()

        cam = call("create_object", type="camera", name="map camera")["save_id"]
        surface = call("create_object", type="surface", name="map surface", texture_path=str(external),
                    values={"SCA_X": 6, "SCA_Y": 6, "SCA_Z": 6})["save_id"]
        call("camera_look_at", save_id=cam, pos=[0, -180, 0], target=[0, 0, 0])
        call("set_environment", sky_clouds_show=False, ground_show=False)
        call("set_playback", marker=0, playing=False)
        resources = [r for r in call("list_resources")["resources"] if r["filename"] == external.name]
        assert len(resources) == 1 and resources[0]["ready"], resources
        sid = resources[0]["save_id"]
        copied = project / external.name
        assert copied.read_bytes() == original and external.read_bytes() == original

        def map_image(path):
            preview(path, cam, renderer="quick", frame=0, remove_background=True)
            return path.read_bytes()

        baseline = map_image(root / f"map-before-{index}.png")
        pixels = png_rgba(baseline)
        opaque = [tuple(pixels[i:i+3]) for i in range(0, len(pixels), 4) if pixels[i+3] == 255]
        assert 0 < len(opaque) < 96 * 64 and len(set(opaque)) >= 2, "map preview is not visible and colored"
        saved = call("project_action", action="save")
        scene = Path(saved["path"])
        assert saved["saved"] and scene.is_file()
        document = json.loads(scene.read_text(encoding="utf-8"))
        entries = [r for r in document["resources"] if r["id"] == sid]
        assert len(entries) == 1 and entries[0]["filename"] == external.name, entries
        assert call("project_action", action="open", path=str(scene))["loaded"]
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            current = [x for x in call("list_resources")["resources"] if x["save_id"] == sid]
            if call("get_app_state")["assets_ready"] and len(current) == 1 and current[0]["ready"]:
                break
            time.sleep(0.1)
        else:
            raise AssertionError("reopened map or editor did not become ready")
        entries = [r for r in call("list_resources")["resources"] if r["save_id"] == sid]
        assert len(entries) == 1 and entries[0]["ready"] and entries[0]["filename"] == external.name, entries
        assert call("get_timeline", save_id=surface)["name"] == "map surface"
        reopened = map_image(root / f"map-after-{index}.png")
        assert reopened == baseline, "surface map preview changed across save and reopen"
        assert png_rgba(reopened) == pixels
        assert copied.read_bytes() == original and external.read_bytes() == original
        renders.append(pixels)
        print(f"map {index} preview sha256: {hashlib.sha256(reopened).hexdigest()}")
    assert len(set(renders)) == 3, "distinct map textures produced identical previews"
    print("minecraft map import and rendered persistence verified")

with tempfile.TemporaryDirectory(prefix="minions-map-cube-") as tmp:
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="map-cube", folder=str(project))
    source = root / "map_cube.dat"
    colors = bytes(0 if x < 32 and y < 32 else (6, 18)[(x // 32 + y // 32) % 2]
                   for y in range(128) for x in range(128))
    nbt = (b"\x0a\x00\x00\x0a\x00\x04data\x07\x00\x06colors"
           + struct.pack(">I", len(colors)) + colors + b"\x00\x00")
    source.write_bytes(gzip.compress(nbt, mtime=0))
    original = source.read_bytes()
    camera = call("create_object", type="camera", name="map camera")["save_id"]
    cube = call("create_object", type="cube", name="map cube", texture_path=str(source),
                values={"SCA_X": 6, "SCA_Y": 6, "SCA_Z": 6})["save_id"]
    call("camera_look_at", save_id=camera, pos=[0, -180, 0], target=[0, 0, 0])
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=0, playing=False)
    resources = [r for r in call("list_resources")["resources"] if r["filename"] == source.name]
    assert len(resources) == 1 and resources[0]["ready"], resources
    sid = resources[0]["save_id"]
    before = root / "cube-before.png"
    preview(before, camera, renderer="quick", frame=0, remove_background=True)
    png = before.read_bytes()
    pixels = png_rgba(png)
    opaque = [tuple(pixels[i:i+3]) for i in range(0, len(pixels), 4) if pixels[i+3] == 255]
    assert 0 < len(opaque) < 96 * 64 and len(set(opaque)) >= 2, "cube map preview is not visible and colored"
    saved = call("project_action", action="save")
    assert saved["saved"]
    scene = Path(saved["path"])
    document = json.loads(scene.read_text(encoding="utf-8"))
    entries = [r for r in document["resources"] if r["id"] == sid]
    assert len(entries) == 1 and entries[0]["filename"] == source.name, entries
    assert call("project_action", action="open", path=str(scene))["loaded"]
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        current = [r for r in call("list_resources")["resources"] if r["save_id"] == sid]
        if len(current) == 1 and current[0]["ready"] and call("get_app_state")["assets_ready"]:
            break
        time.sleep(0.1)
    else:
        raise AssertionError("reopened cube map did not become ready")
    assert current[0]["filename"] == source.name
    assert call("get_timeline", save_id=cube)["name"] == "map cube"
    after = root / "cube-after.png"
    preview(after, camera, renderer="quick", frame=0, remove_background=True)
    assert after.read_bytes() == png, "cube map preview changed across save and reopen"
    assert source.read_bytes() == original and (project / source.name).read_bytes() == original
    print("minecraft map cube persistence verified")

with tempfile.TemporaryDirectory(prefix="minions-custom-font-") as tmp:
    root = Path(tmp)
    bundled = Path(__file__).resolve().parents[1] / "Assets/Data/Fonts"
    assert bundled.is_dir(), bundled
    references = []
    previous_sid = None
    for index, name in enumerate(("notomono_regular.ttf", "rubik_medium.ttf")):
        project = root / f"font-project-{index}"
        call("project_action", action="new", name="font-test", folder=str(project))
        if previous_sid is not None:
            assert not any(r["save_id"] == previous_sid for r in call("list_resources")["resources"])
        source_dir = root / f"fonte-ç-{index}"
        source_dir.mkdir()
        external = source_dir / f"fonte-Ω-{index}.ttf"
        original = (bundled / name).read_bytes()
        external.write_bytes(original)
        font = call("import_asset", path=str(external), type="font")
        sid = font["save_id"]
        previous_sid = sid
        copied = project / font["filename"]
        assert font["filename"] == external.name, font
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            current = [r for r in call("list_resources")["resources"] if r["save_id"] == sid]
            if len(current) == 1 and current[0]["ready"] and call("get_app_state")["assets_ready"]:
                break
            time.sleep(0.1)
        else:
            raise AssertionError("imported font did not become ready")
        assert current[0]["filename"] == external.name
        assert copied.read_bytes() == original and external.read_bytes() == original

        camera = call("create_object", type="camera", name="font camera")["save_id"]
        text_obj = call("create_object", type="text", name="font text", text="Ab9 Ω ç",
                        values={"SCA_X": 5, "SCA_Y": 5, "SCA_Z": 5})["save_id"]
        call("camera_look_at", save_id=camera, pos=[0, -180, 0], target=[0, 0, 0])
        call("set_environment", sky_clouds_show=False, ground_show=False)
        call("set_playback", marker=0, playing=False)

        def font_preview(path):
            preview(path, camera, renderer="quick", frame=0, remove_background=True)
            png = path.read_bytes()
            pixels = png_rgba(png)
            visible = sum(pixels[i] != 0 for i in range(3, len(pixels), 4))
            assert 0 < visible < 96 * 64, "custom font text was not visible"
            return png, pixels

        def reopen_font(scene):
            assert call("project_action", action="open", path=str(scene))["loaded"]
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                current = [r for r in call("list_resources")["resources"] if r["save_id"] == sid]
                if len(current) == 1 and current[0]["ready"] and call("get_app_state")["assets_ready"]:
                    break
                time.sleep(0.1)
            else:
                raise AssertionError("reopened font did not become ready")
            assert current[0]["filename"] == external.name
            assert call("get_timeline", save_id=text_obj)["name"] == "font text"
            assert external.read_bytes() == original and copied.read_bytes() == original

        saved = call("project_action", action="save")
        scene = Path(saved["path"])
        assert saved["saved"] and scene.is_file()
        scene_original = scene.read_bytes()
        document = json.loads(scene_original)
        entries = [r for r in document["resources"] if r["id"] == sid]
        assert len(entries) == 1 and entries[0]["filename"] == external.name, entries

        def text_settings(doc):
            entries = [t for t in doc["timelines"] if t["id"] == text_obj]
            assert len(entries) == 1 and "text_aa" in entries[0], entries
            return entries[0]

        settings = text_settings(document)
        settings["text_font"] = sid
        settings["text_aa"] = True
        aa_scene = project / "font-aa.miproject"
        aa_scene.write_text(json.dumps(document, ensure_ascii=False), encoding="utf-8")
        reopen_font(aa_scene)
        aa = font_preview(root / f"font-aa-before-{index}.png")
        result = call("project_action", action="save")
        assert result["saved"]
        aa_original = aa_scene.read_bytes()
        document = json.loads(aa_original)
        settings = text_settings(document)
        assert settings["text_font"] == sid and settings["text_aa"], settings
        reopen_font(aa_scene)
        assert font_preview(root / f"font-aa-after-{index}.png") == aa
        assert aa_scene.read_bytes() == aa_original and scene.read_bytes() == scene_original

        settings["text_aa"] = False
        noaa_scene = project / "font-noaa.miproject"
        noaa_scene.write_text(json.dumps(document, ensure_ascii=False), encoding="utf-8")
        reopen_font(noaa_scene)
        noaa = font_preview(root / f"font-noaa-before-{index}.png")
        assert aa[1] != noaa[1], "anti-aliased and non-anti-aliased font previews matched"
        result = call("project_action", action="save")
        assert result["saved"]
        settings = text_settings(json.loads(noaa_scene.read_text(encoding="utf-8")))
        assert settings["text_font"] == sid and not settings["text_aa"], settings
        reopen_font(noaa_scene)
        assert font_preview(root / f"font-noaa-after-{index}.png") == noaa
        assert aa_scene.read_bytes() == aa_original and scene.read_bytes() == scene_original
        references.append(aa[1])
        print(f"custom font {index} aa/noaa sha256: {hashlib.sha256(aa[0]).hexdigest()} {hashlib.sha256(noaa[0]).hexdigest()}")
    assert references[0] != references[1], "distinct font families produced identical previews"
    call("project_action", action="new", name="font-cleanup", folder=str(root / "cleanup"))
    assert not any(r["save_id"] == previous_sid for r in call("list_resources")["resources"])
    print("custom font import, rendering and persistence verified")

with tempfile.TemporaryDirectory(prefix="minions-font-binding-") as tmp:
    root = Path(tmp)
    project = root / "project"
    bundled = Path(__file__).resolve().parents[1] / "Assets/Data/Fonts"
    assert bundled.is_dir(), bundled
    call("project_action", action="new", name="font-binding", folder=str(project))
    sources = []
    ids = []
    for name in ("notomono_regular.ttf", "rubik_medium.ttf"):
        external = root / name
        original = (bundled / name).read_bytes()
        external.write_bytes(original)
        font = call("import_asset", path=str(external), type="font")
        sid = font["save_id"]
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            current = [r for r in call("list_resources")["resources"] if r["save_id"] == sid]
            if len(current) == 1 and current[0]["ready"] and call("get_app_state")["assets_ready"]:
                break
            time.sleep(0.1)
        else:
            raise AssertionError("imported font did not become ready")
        copied = project / font["filename"]
        assert copied.read_bytes() == original
        sources.append((external, copied, original))
        ids.append(sid)
    assert ids[0] != ids[1]

    def png_chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)

    texture = root / "texture.png"
    pixels = b"".join(b"\x00" + bytes((64, 192, 32, 255)) * 16 for _ in range(16))
    texture.write_bytes(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0))
                        + png_chunk(b"IDAT", zlib.compress(pixels)) + png_chunk(b"IEND", b""))
    tex = call("import_asset", path=str(texture), type="texture")
    assert tex["ready"], tex

    camera = call("create_object", type="camera", name="font camera")["save_id"]
    text_obj = call("create_object", type="text", name="font text", text="Ab9 Ω ç",
                    values={"SCA_X": 5, "SCA_Y": 5, "SCA_Z": 5})["save_id"]
    call("camera_look_at", save_id=camera, pos=[0, -180, 0], target=[0, 0, 0])
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=0, playing=False)

    def bind_font(sid):
        result = call("bind_resource", save_id=text_obj, resource_save_id=sid, slot="font")
        assert result["ok"] and result["save_id"] == text_obj and result["resource_save_id"] == sid, result
        assert call("get_app_state")["project_changed"]

    def font_image(path):
        preview(path, camera, renderer="quick", frame=0, remove_background=True)
        png = path.read_bytes()
        pixels = png_rgba(png)
        visible = sum(pixels[i] != 0 for i in range(3, len(pixels), 4))
        assert 0 < visible < 96 * 64, "font text was not visible"
        return png, pixels

    saved = call("project_action", action="save")
    assert saved["saved"]
    unbound = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    entries = [t for t in unbound["timelines"] if t["id"] == text_obj]
    assert len(entries) == 1 and isinstance(entries[0]["text_aa"], bool), entries
    original_aa = entries[0]["text_aa"]

    def save_font(sid):
        result = call("project_action", action="save")
        assert result["saved"]
        scene = Path(result["path"])
        document = json.loads(scene.read_text(encoding="utf-8"))
        entries = [t for t in document["timelines"] if t["id"] == text_obj]
        assert len(entries) == 1 and entries[0]["text_font"] == sid and entries[0]["text_aa"] == original_aa, (entries, sid, original_aa)
        return scene, document

    def open_font(scene, sid, reference, path):
        assert call("project_action", action="open", path=str(scene))["loaded"]
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            current = [r for r in call("list_resources")["resources"] if r["save_id"] == sid]
            if len(current) == 1 and current[0]["ready"] and call("get_app_state")["assets_ready"]:
                break
            time.sleep(0.1)
        else:
            raise AssertionError("reopened font did not become ready")
        assert call("get_timeline", save_id=text_obj)["name"] == "font text"
        assert font_image(path) == reference

    bind_font(ids[0])
    first = font_image(root / "first.png")
    scene, document = save_font(ids[0])
    open_font(scene, ids[0], first, root / "first-reopened.png")
    persisted = scene.read_bytes()
    state = call("get_app_state")
    timeline = call("get_timeline", save_id=text_obj)
    assert not state["project_changed"]
    for slot, resource_id, reason in (
        ("font", tex["save_id"], "Font binding requires a font resource"),
        ("font", "missing-font-id", "Resource not found"),
        ("not-a-slot", ids[1], "Timeline has no template"),
    ):
        failure = call("bind_resource", save_id=text_obj, resource_save_id=resource_id, slot=slot, error=True)
        assert reason in failure["content"][0]["text"], failure
        assert call("get_app_state") == state and call("get_timeline", save_id=text_obj) == timeline
        assert scene.read_bytes() == persisted
        assert font_image(root / "unchanged.png") == first

    bind_font(ids[1])
    second = font_image(root / "second.png")
    assert second[1] != first[1], "distinct fonts did not change text rendering"
    scene, document = save_font(ids[1])
    open_font(scene, ids[1], second, root / "second-reopened.png")
    for external, copied, original in sources:
        assert external.read_bytes() == original and copied.read_bytes() == original
    print("standalone text font binding, invalid requests and roundtrip verified")

    cube = call("create_object", type="cube", name="cube")["save_id"]
    result = call("bind_resource", save_id=cube, resource_save_id=tex["save_id"], slot="texture")
    assert result["ok"], result
    saved = call("project_action", action="save")
    persisted = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    assert any(t.get("shape", {}).get("tex") == tex["save_id"] for t in persisted["templates"]), persisted["templates"]
    print("existing templated texture binding verified")

with tempfile.TemporaryDirectory(prefix="minions-project-index-") as tmp:
    import copy
    import hashlib
    import os
    import time
    import zlib

    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="reference-index", folder=str(project))
    def png_chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)

    texture_source = root / "index-texture.png"
    pixels = b"".join(b"\x00" + bytes((40, 180, 80, 255)) * 16 for _ in range(16))
    texture_bytes = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0))
                     + png_chunk(b"IDAT", zlib.compress(pixels)) + png_chunk(b"IEND", b""))
    texture_source.write_bytes(texture_bytes)
    resource = call("import_asset", path=str(texture_source), type="texture")
    texture_id = resource["save_id"]
    texture_copy = project / resource["filename"]
    assert resource["ready"] and texture_copy.read_bytes() == texture_bytes
    camera = call("create_object", type="camera", name="index camera")["save_id"]
    anchor = call("create_object", type="folder", name="index anchor",
                  values={"POS_X": 80, "POS_Y": 40})["save_id"]
    group = call("create_object", type="folder", name="index group")["save_id"]
    cube = call("create_object", type="cube", name="index cube", parent_save_id=group,
                values={"SCA_X": 5, "SCA_Y": 5, "SCA_Z": 5})["save_id"]
    call("add_keyframe", save_id=cube, frame=0, values={"POS_X": -10, "LOOK_AT_TARGET": anchor, "TEXTURE_OBJ": texture_id, "TRANSITION": "linear"})
    call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 10, "LOOK_AT_TARGET": anchor, "TEXTURE_OBJ": texture_id})
    for frame in range(20, 120, 10):
        call("add_keyframe", save_id=cube, frame=frame, values={
            "POS_X": -10 if frame % 20 == 0 else 10, "POS_Z": frame // 10,
            "LOOK_AT_TARGET": anchor, "TEXTURE_OBJ": texture_id, "TRANSITION": "linear"})

    collision_parent = call("create_object", type="folder", name="collision parent")["save_id"]
    collision_child = call("create_object", type="folder", name="collision child",
                           parent_save_id=collision_parent)["save_id"]
    call("camera_look_at", save_id=camera, pos=[0, -180, 0], target=[0, 0, 0])
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=5, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    seed = Path(saved["path"])
    original = seed.read_bytes()
    document = json.loads(original)
    seed_tl = {t["id"]: t for t in document["timelines"]}
    assert seed_tl[cube]["parent"] == group and seed_tl[collision_child]["parent"] == collision_parent
    assert len(seed_tl[cube]["keyframes"]) == 12, seed_tl[cube]["keyframes"]
    assert all(sid in json.dumps(seed_tl[cube]["keyframes"]) for sid in (anchor, texture_id)), seed_tl[cube]["keyframes"]

    def replace_ids(value, mapping):
        if isinstance(value, str):
            return mapping.get(value, value)
        if isinstance(value, list):
            return [replace_ids(v, mapping) for v in value]
        if isinstance(value, dict):
            return {k: replace_ids(v, mapping) for k, v in value.items()}
        return value

    def picture(path):
        preview(path, camera, renderer="quick", frame=5, remove_background=True)
        return path.read_bytes()

    seed_image = picture(root / "seed.png")
    copies = 512
    expected = {}
    children = []
    root_parent = seed_tl[group]["parent"]
    first_index = max(t["parent_tree_index"] for t in seed_tl.values() if t["parent"] == root_parent) + 1
    for i in range(copies):
        gid, cid = f"G{i:015X}", f"C{i:015X}"
        assert gid not in seed_tl and cid not in seed_tl
        mapping = {group: gid, cube: cid}
        parent = replace_ids(copy.deepcopy(seed_tl[group]), mapping)
        child = replace_ids(copy.deepcopy(seed_tl[cube]), mapping)
        parent.update(name=f"index group {i}", hide=True, parent_tree_index=first_index+i)
        child.update(name=f"index cube {i}", hide=True, parent_tree_index=0)
        assert child["parent"] == gid and all(sid in json.dumps(child["keyframes"]) for sid in (anchor, texture_id))
        document["timelines"].extend((parent, child))
        expected[gid] = root_parent
        expected[cid] = gid
        children.append(cid)
    large = project / "large.miproject"
    large.write_text(json.dumps(document, ensure_ascii=False), encoding="utf-8")
    expected_count = len(document["timelines"])
    keyframe_count = sum(len(t.get("keyframes", {})) for t in document["timelines"])
    serialized_fields = sum(len(values) for t in document["timelines"] for values in t.get("keyframes", {}).values())
    print(f"project combined open benchmark scene {expected_count} timelines {keyframe_count} keyframes "
          f"{serialized_fields} serialized keyframe fields", flush=True)

    def open_large(path, trial=None):
        started = time.perf_counter()
        assert call("project_action", action="open", path=str(path))["loaded"]
        response_ms = 1000 * (time.perf_counter() - started)
        print(f"project open wall_ms {response_ms:.3f}", flush=True)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            state = call("get_app_state")
            if state["assets_ready"]:
                break
            time.sleep(0.05)
        else:
            raise AssertionError("editor did not become ready")
        assert any(r["save_id"] == texture_id and r["ready"] for r in call("list_resources")["resources"])
        ready_ms = 1000 * (time.perf_counter() - started)
        if trial is not None:
            mode, phase = trial
            print(f"project open abba {mode} {phase} response_ms {response_ms:.3f} ready_ms {ready_ms:.3f}", flush=True)
        assert texture_copy.read_bytes() == texture_bytes and texture_source.read_bytes() == texture_bytes
        return state

    def check_live(count):
        state = call("get_app_state")
        assert state["timeline_count"] == count, (state["timeline_count"], count)
        for i in (0, 1, copies//2, copies-1):
            child = call("get_timeline", save_id=children[i])
            assert child["parent_save_id"] == expected[children[i]] and child["name"] == f"index cube {i}", child
        assert call("get_timeline", save_id=cube)["parent_save_id"] == group

    def save_check(path, copy=False):
        result = call("project_action", action="save", **({"path": str(path)} if copy else {}))
        assert result["saved"] and Path(result["path"]) == path
        data = json.loads(path.read_text(encoding="utf-8"))
        entries = {t["id"]: t for t in data["timelines"]}
        assert len(entries) == len(data["timelines"])
        normalized = []
        for sid, parent in expected.items():
            t = entries[sid]
            assert t["parent"] == parent, (sid, t["parent"], parent)
            if sid.startswith("C"):
                assert t["temp"] == seed_tl[cube]["temp"] and all(ref in json.dumps(t["keyframes"]) for ref in (anchor, texture_id)), t
                normalized.append({"id": sid, "parent": expected[sid],
                    "temp": "shared-template", "keyframes": replace_ids(t["keyframes"], {anchor: "anchor", texture_id: "texture"})})
            else:
                normalized.append({"id": sid, "parent": "root"})
        digest = hashlib.sha256(json.dumps(normalized, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
        return data, digest

    open_large(large)
    check_live(expected_count)
    assert picture(root / "large.png") == seed_image, "hidden cloned objects changed the seed image"
    data, digest = save_check(large)
    assert seed.read_bytes() == original
    open_large(large)
    check_live(expected_count)
    assert picture(root / "large-reopened.png") == seed_image
    _, reopened_digest = save_check(large)
    assert reopened_digest == digest
    print(f"large project {len(expected)} cloned timeline references sha256 {digest}", flush=True)
    print(f"large project preview sha256 {hashlib.sha256(seed_image).hexdigest()}", flush=True)

    control_name = os.environ.get("MINEIMATOR_PROJECT_LOAD_BENCHMARK_CONTROL")
    if control_name:
        control = Path(control_name)
        assert control.is_file(), control
        measured_source = large.read_bytes()
        warmup = ("legacy", "adaptive", "adaptive", "legacy")
        trials = warmup * 3
        try:
            for i, mode in enumerate(warmup):
                phase = f"warmup-{i}"
                control.write_text(f"{mode} {phase}", encoding="ascii")
                state = open_large(large, (mode, phase))
                assert state["timeline_count"] == expected_count
                assert large.read_bytes() == measured_source
            for i, mode in enumerate(trials):
                phase = f"timed-{i}"
                control.write_text(f"{mode} {phase}", encoding="ascii")
                state = open_large(large, (mode, phase))
                assert state["timeline_count"] == expected_count
                assert large.read_bytes() == measured_source
            all_semantics = {}
            for mode in ("legacy", "adaptive"):
                phase = "verify"
                control.write_text(f"{mode} {phase}", encoding="ascii")
                open_large(large, (mode, phase))
                check_live(expected_count)
                assert picture(root / f"abba-{mode}.png") == seed_image
                mode_data, mode_digest = save_check(project / f"abba-{mode}.miproject", copy=True)
                sections = {}
                for section in ("project", "render", "environment", "templates", "timelines", "resources", "markers"):
                    value = mode_data.get(section)
                    if isinstance(value, list) and all(isinstance(v, dict) and "id" in v for v in value):
                        value = sorted(value, key=lambda entry: str(entry["id"]))
                    sections[section] = value
                all_semantics[mode] = sections
                assert mode_digest == digest and large.read_bytes() == measured_source
                print(f"project open abba {mode} semantic sha256 {mode_digest} preview sha256 "
                      f"{hashlib.sha256(seed_image).hexdigest()}", flush=True)
            assert all_semantics["legacy"] == all_semantics["adaptive"], "complete saved scene sections differ"
            full_digest = hashlib.sha256(json.dumps(all_semantics["adaptive"], sort_keys=True, separators=(",", ":")).encode()).hexdigest()
            print(f"project open abba complete semantic sha256 {full_digest}", flush=True)
            print("project open abba semantic and preview parity verified", flush=True)
        finally:
            control.write_text("adaptive setup", encoding="ascii")

    asset = project / "collision.miobject"
    current = {t["id"]: t for t in data["timelines"]}
    asset.write_text(json.dumps({"format": data["format"], "created_in": data["created_in"],
                                 "resources": [], "templates": [],
                                 "timelines": [current[collision_parent], current[collision_child]]},
                                ensure_ascii=False), encoding="utf-8")
    before_ids = set(current)
    started = time.perf_counter()
    imported = call("import_asset_to_scene", path=str(asset))
    print(f"collision import wall_ms {1000 * (time.perf_counter() - started):.3f}", flush=True)
    assert imported["ok"] and imported["created_count"] == 2, imported
    created = imported["created_timelines"]
    new_ids = {t["save_id"] for t in created}
    assert len(new_ids) == 2 and not new_ids & before_ids, created
    new_child = next(t for t in created if t["name"] == "collision child")
    new_parent = next(t for t in created if t["name"] == "collision parent")
    assert new_child["parent_save_id"] == new_parent["save_id"], created
    assert call("get_timeline", save_id=collision_child)["parent_save_id"] == collision_parent
    data, after_digest = save_check(large)
    assert after_digest == digest and len(data["timelines"]) == expected_count + 2
    open_large(large)
    check_live(expected_count + 2)
    assert call("get_timeline", save_id=new_child["save_id"])["parent_save_id"] == new_parent["save_id"]
    assert call("get_timeline", save_id=collision_child)["parent_save_id"] == collision_parent
    assert picture(root / "collision-reopened.png") == seed_image
    assert seed.read_bytes() == original
    print("large project reference resolution and collision remap verified")

with tempfile.TemporaryDirectory(prefix="minions-value-alias-") as tmp:
    import copy

    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="value-alias", folder=str(project))
    camera = call("create_object", type="camera", name="alias camera")["save_id"]
    call("create_object", type="cube", name="alias cube", values={"SCA_X": 5, "SCA_Y": 5, "SCA_Z": 5})
    environment = call("create_object", type="environment", name="alias environment")["save_id"]
    call("add_keyframe", save_id=environment, frame=0, values={"ENV_SKY_TIME": 45, "TRANSITION": "linear"})
    call("add_keyframe", save_id=environment, frame=10, values={"ENV_SKY_TIME": 120})
    call("camera_look_at", save_id=camera, pos=[0, -180, 0], target=[0, 0, 0])
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=5, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    scene = Path(saved["path"])
    source = scene.read_bytes()
    document = json.loads(source)
    reference = next(t for t in document["timelines"] if t["id"] == environment)
    assert set(reference["keyframes"]) == {"0", "10"}, reference["keyframes"]
    assert reference["keyframes"]["10"]["ENV_SKY_TIME"] == 120, reference["keyframes"]
    def sky_samples():
        samples = []
        for frame in (0, 5, 10):
            call("set_playback", marker=frame, playing=False)
            samples.append(call("get_environment")["sky_time"])
        call("set_playback", marker=5, playing=False)
        return samples

    before_samples = sky_samples()
    assert before_samples[0] == 45 and before_samples[2] == 120, before_samples
    before = root / "before.png"
    preview(before, camera, renderer="quick", frame=5, remove_background=True)
    image = before.read_bytes()

    altered = copy.deepcopy(document)
    changed = next(t for t in altered["timelines"] if t["id"] == environment)
    for values in changed["keyframes"].values():
        if "ENV_SKY_TIME" in values:
            values["BG_SKY_TIME"] = values.pop("ENV_SKY_TIME")
        values["FUTURE_VALUE_TEST"] = 17
        values["123"] = 23
    alias = project / "alias.miproject"
    alias.write_text(json.dumps(altered, ensure_ascii=False), encoding="utf-8")
    assert call("project_action", action="open", path=str(alias))["loaded"]
    assert sky_samples() == before_samples
    after = root / "after.png"
    preview(after, camera, renderer="quick", frame=5, remove_background=True)
    assert after.read_bytes() == image, "legacy value alias changed the scene preview"
    saved = call("project_action", action="save")
    assert saved["saved"] and Path(saved["path"]) == alias
    canonical = next(t for t in json.loads(alias.read_bytes())["timelines"] if t["id"] == environment)
    assert canonical["keyframes"] == reference["keyframes"], (reference["keyframes"], canonical["keyframes"])
    assert canonical.get("default_values", {}) == reference.get("default_values", {})
    assert scene.read_bytes() == source
    print("legacy value alias and unknown/numeric-string value names roundtrip verified")

with tempfile.TemporaryDirectory(prefix="minions-reset-delete-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="reset-delete", folder=str(root / "project"))
    target = call("create_object", type="folder", name="look target")["save_id"]
    parent = call("create_object", type="folder", name="parent")["save_id"]
    other = call("create_object", type="folder", name="other parent")["save_id"]
    cube = call("create_object", type="cube", name="animated", parent_save_id=parent)["save_id"]
    call("add_keyframe", save_id=cube, frame=0, values={"POS_X": 2, "LOOK_AT_TARGET": target})
    call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 5, "LOOK_AT_TARGET": target})
    def timeline_data():
        path = Path(call("project_action", action="save")["path"])
        return path, {t["id"]: t for t in json.loads(path.read_text(encoding="utf-8"))["timelines"]}
    scene, before = timeline_data()
    assert target in json.dumps(before[cube]["keyframes"])
    assert before[cube]["parent"] == parent
    call("set_timeline_parent", save_id=cube, parent_save_id=other)
    _, moved = timeline_data()
    assert moved[cube]["parent"] == other and moved[cube]["keyframes"] == before[cube]["keyframes"]
    assert call("delete_timeline", save_id=target)["deleted_save_id"] == target
    _, deleted = timeline_data()
    assert target not in deleted and target not in json.dumps(deleted[cube]["keyframes"])
    assert deleted[cube]["parent"] == other
    assert call("history_action", action="undo")["ok"]
    _, undone = timeline_data()
    assert target in undone and undone[cube]["parent"] == other
    assert call("history_action", action="redo")["ok"]
    _, redone = timeline_data()
    assert target not in redone and target not in json.dumps(redone[cube]["keyframes"])
    assert redone[cube]["keyframes"] == deleted[cube]["keyframes"] and redone[cube]["parent"] == other
    assert call("project_action", action="open", path=str(scene))["loaded"]
    _, reopened = timeline_data()
    assert reopened[cube]["parent"] == other and reopened[cube]["keyframes"] == redone[cube]["keyframes"]
    print("ordinary reparent/delete/undo/redo keyframe references verified", flush=True)
