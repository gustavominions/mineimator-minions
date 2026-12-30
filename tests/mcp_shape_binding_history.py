import argparse
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import wave
import zlib

parser = argparse.ArgumentParser(description="native shape resource binding history regression for disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json",
                                                     "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def png(path, color):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)
    data = (b"\x00" + bytes(color) * 8) * 8
    path.write_bytes(b"\x89PNG\r\n\x1a\n" +
                     chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(data)) + chunk(b"IEND", b""))


def bind(sid, slot, res, *, error=False):
    out = call("bind_resource", save_id=sid, slot=slot, resource_save_id=res, error=error)
    if not error:
        assert out["ok"] and out["save_id"] == sid and out["resource_save_id"] == res, out
    return out


def saved_shapes(a, b):
    saved = call("project_action", action="save")
    assert saved["saved"], saved
    scene = Path(saved["path"])
    native = json.loads(scene.read_text(encoding="utf-8"))
    timelines = {entry["id"]: entry for entry in native["timelines"]}
    templates = {entry["id"]: entry for entry in native["templates"]}
    assert a in timelines and b in timelines, timelines
    a_temp = timelines[a]["temp"]
    b_temp = timelines[b]["temp"]
    assert a_temp != b_temp, timelines
    shapes = {}
    for sid, temp in ((a, a_temp), (b, b_temp)):
        shape = templates[temp]["shape"]
        shapes[sid] = {key: shape.get(key) for key in ("tex", "tex_material", "tex_normal")}
    return scene, shapes


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-shape-binding-") as tmp:
    folder = Path(tmp)
    red_path = folder / "solid-red.png"
    blue_path = folder / "solid-blue.png"
    silent_path = folder / "silent.wav"
    png(red_path, (230, 20, 15))
    png(blue_path, (12, 40, 235))
    with wave.open(str(silent_path), "wb") as audio:
        audio.setnchannels(1)
        audio.setsampwidth(2)
        audio.setframerate(8000)
        audio.writeframes(b"\x00" * 4000)
    call("project_action", action="new", name="shape-binding", folder=str(folder))
    a = call("create_object", type="cube", name="shape-a")["save_id"]
    b = call("create_object", type="cube", name="shape-b")["save_id"]
    textures = [call("import_asset", type="texture", path=str(path)) for path in (red_path, blue_path)]
    assert all(entry["ready"] for entry in textures), textures
    red, blue = (entry["save_id"] for entry in textures)
    silent = call("import_asset", type="sound", path=str(silent_path))["save_id"]
    assert len({red, blue, silent}) == 3
    call("rename_timeline", save_id=b, new_name="shape-b-final")
    scene, initial = saved_shapes(a, b)
    resources = {entry["save_id"] for entry in call("list_resources")["resources"]}
    assert {red, blue, silent} <= resources

    steps = [(a, "texture", red, "tex"), (a, "texture", blue, "tex"),
             (b, "material", red, "tex_material"), (b, "normal", blue, "tex_normal")]
    expected = [initial]
    for sid, slot, res, key in steps:
        call("select_timelines", save_ids=[b if sid == a else a])
        selected = call("get_app_state")["selected_save_ids"]
        bind(sid, slot, res)
        assert call("get_app_state")["selected_save_ids"] == selected
        next_state = {target: fields.copy() for target, fields in expected[-1].items()}
        next_state[sid][key] = res
        expected.append(next_state)
        _, now = saved_shapes(a, b)
        assert now == expected[-1], (slot, now, expected[-1])

    for index in range(len(steps) - 1, -1, -1):
        call("select_timelines", save_ids=[a if index % 2 else b])
        call("history_action", action="undo")
        _, now = saved_shapes(a, b)
        assert now == expected[index], ("undo did not restore the requested resource slot", index, now, expected[index])
        assert call("get_timeline", save_id=b)["name"] == "shape-b-final"

    for index in range(1, len(steps) + 1):
        call("select_timelines", save_ids=[b if index % 2 else a])
        call("history_action", action="redo")
        _, now = saved_shapes(a, b)
        assert now == expected[index], ("redo did not restore the requested resource slot", index, now, expected[index])

    final = expected[-1]
    selection = call("get_app_state")["selected_save_ids"]
    assert not call("get_app_state")["project_changed"]
    bind(b, "normal", blue)
    assert not call("get_app_state")["project_changed"]
    bind(a, "texture", silent, error=True)
    clean = call("get_app_state")
    assert not clean["project_changed"] and clean["selected_save_ids"] == selection, clean
    _, now = saved_shapes(a, b)
    assert now == final
    call("history_action", action="undo")
    _, now = saved_shapes(a, b)
    assert now == expected[-2], ("no-op or rejected binding changed history", now, expected[-2])
    call("history_action", action="redo")
    scene, now = saved_shapes(a, b)
    assert now == final
    assert {entry["save_id"] for entry in call("list_resources")["resources"]} == resources
    assert red_path.is_file() and blue_path.is_file() and silent_path.is_file()
    call("project_action", action="open", path=str(scene))
    _, now = saved_shapes(a, b)
    assert now == final
    assert {entry["save_id"] for entry in call("list_resources")["resources"]} == resources

print("shape texture, material and normal bindings preserve independent native history, resources, and saved project state")
