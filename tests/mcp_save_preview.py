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
    failures = []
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

        def report_state(stage):
            print(stage, "app", json.dumps(call("get_app_state"), sort_keys=True), flush=True)
            print(stage, "environment", json.dumps(call("get_environment"), sort_keys=True), flush=True)
            print(stage, "camera", json.dumps(call("get_timeline", save_id=cam), sort_keys=True), flush=True)
            print(stage, "surface", json.dumps(call("get_timeline", save_id=surface), sort_keys=True), flush=True)
            print(stage, "resource", json.dumps([x for x in call("list_resources")["resources"] if x["save_id"] == sid], sort_keys=True), flush=True)

        def coverage(p):
            opaque = [i for i in range(96 * 64) if p[i*4+3] == 255]
            visible = [i for i in range(96 * 64) if p[i*4+3] > 0]
            palette = {tuple(p[i*4:i*4+3]) for i in opaque}
            bounds = None if not visible else (
                min(i % 96 for i in visible), min(i // 96 for i in visible),
                max(i % 96 for i in visible), max(i // 96 for i in visible))
            return {"transparent": 96 * 64 - len(visible), "opaque": len(opaque),
                    "partial": len(visible) - len(opaque), "bounds": bounds,
                    "opaque_rgb_colors": len(palette)}

        def report_images(stage, a, b):
            pa, pb = png_rgba(a), png_rgba(b)
            assert len(pa) == len(pb) == 96 * 64 * 4
            diff = [abs(x-y) for x, y in zip(pa, pb)]
            pixels = sum(pa[i:i+4] != pb[i:i+4] for i in range(0, len(pa), 4))
            alpha = sum(pa[i] != pb[i] for i in range(3, len(pa), 4))
            print(stage, "png", hashlib.sha256(a).hexdigest(), hashlib.sha256(b).hexdigest(),
                  "rgba", hashlib.sha256(pa).hexdigest(), hashlib.sha256(pb).hexdigest(),
                  "changed_pixels", pixels, "alpha_changes", alpha, "max_channel_delta", max(diff),
                  "mean_channel_delta", sum(diff) / len(diff),
                  "coverage_before", coverage(pa), "coverage_after", coverage(pb), flush=True)

        report_state("before map preview")
        baseline = map_image(root / f"map-before-{index}.png")
        repeat = map_image(root / f"map-before-repeat-{index}.png")
        report_images("before repeat", baseline, repeat)
        saved = call("project_action", action="save")
        scene = Path(saved["path"])
        assert saved["saved"] and scene.is_file()
        document = json.loads(scene.read_text(encoding="utf-8"))
        entries = [r for r in document["resources"] if r["id"] == sid]
        assert len(entries) == 1 and entries[0]["filename"] == external.name, entries
        print("saved map document keys", sorted(document), flush=True)
        for key in ("resources", "templates", "timelines", "project"):
            if key in document:
                print("saved", key, json.dumps(document[key], sort_keys=True), flush=True)
        report_state("after ordinary save")
        saved_preview = map_image(root / f"map-saved-{index}.png")
        report_images("after ordinary save", baseline, saved_preview)
        assert call("project_action", action="open", path=str(scene))["loaded"]
        report_state("immediately after reopen")
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            current = [x for x in call("list_resources")["resources"] if x["save_id"] == sid]
            if call("get_app_state")["assets_ready"] and len(current) == 1 and current[0]["ready"]:
                break
            time.sleep(0.1)
        else:
            raise AssertionError("reopened map or editor did not become ready")
        report_state("ready after reopen")
        entries = [r for r in call("list_resources")["resources"] if r["save_id"] == sid]
        assert len(entries) == 1 and entries[0]["ready"] and entries[0]["filename"] == external.name, entries
        assert call("get_timeline", save_id=surface)["name"] == "map surface"
        reopened = map_image(root / f"map-after-{index}.png")
        report_images("reopened ready", baseline, reopened)
        reopened_repeat = map_image(root / f"map-after-repeat-{index}.png")
        report_images("reopened repeat", reopened, reopened_repeat)
        if reopened != baseline:
            failures.append(f"map {index} preview changed across save and reopen")
        stats = coverage(png_rgba(baseline))
        if not (0 < stats["opaque"] < 96 * 64 and stats["opaque_rgb_colors"] >= 2):
            failures.append(f"map {index} initial preview was not visible and colored: {stats}")
        assert copied.read_bytes() == original and external.read_bytes() == original
        renders.append(reopened)
        print(f"map {index} preview sha256: {hashlib.sha256(reopened).hexdigest()}")
    assert len(set(renders)) == 3, "distinct map textures produced identical previews"
    assert not failures, failures
    print("minecraft map import and rendered persistence verified")
