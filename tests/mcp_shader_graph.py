import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native shader graph rendering, history and persistence regression")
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


def render(camera, mode):
    args = {"camera_save_id": camera, "renderer": mode, "frame": 0, "width": 96, "height": 64}
    if mode == "realistic":
        args["samples"] = 2
    result = call("render_camera_frame", raw=True, **args)
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", image[16:24]) == (96, 64)
    return hashlib.sha256(image).hexdigest()


def saved_scene():
    out = call("project_action", action="save")
    assert out["saved"], out
    path = Path(out["path"])
    return path, json.loads(path.read_text(encoding="utf-8"))


def read_graph(sid):
    return call("get_shader_graph", save_id=sid)


def graph_document():
    return {"version": 1, "nodes": [
        {"id": 10, "op": "mix", "inputs": [1, 2, 3]},
        {"id": 1, "op": "color", "value": [1, 0, 0]},
        {"id": 2, "op": "color", "value": [1, 1, 0]},
        {"id": 3, "op": "scalar", "value": 0.25},
        {"id": 4, "op": "add", "inputs": [3, 3]},
        {"id": 5, "op": "scalar", "value": 0.2}],
        "outputs": {"tint": 10, "roughness": 4, "metallic": 3, "emissive": 5}}


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-shader-graph-") as tmp:
    call("project_action", action="new", name="shader-graph", folder=tmp)
    camera = call("create_object", type="camera", name="shader-camera")["save_id"]
    a = call("create_object", type="cube", name="shader-shape")["save_id"]
    b = call("create_object", type="sphere", name="other-shape",
             values={"POS_X": 70, "POS_Y": 35, "POS_Z": 5})["save_id"]
    call("camera_look_at", save_id=camera, pos=[-100, 0, 50], target=[0, 0, 10])
    call("set_environment", ground_show=False)
    call("set_playback", marker=0, playing=False)

    modes = ("standard", "realistic")
    original = {mode: render(camera, mode) for mode in modes}
    assert {mode: render(camera, mode) for mode in modes} == original
    original_pose = call("get_timeline", save_id=a)["values"]
    other_pose = call("get_timeline", save_id=b)["values"]
    assert read_graph(a)["status"] == "empty" and read_graph(b)["graph"] is None
    _, native = saved_scene()
    assert not any("material_graph" in entry for entry in native["timelines"])

    call("select_timelines", save_ids=[b])
    authored = graph_document()
    active = call("set_shader_graph", save_id=a, graph=authored)
    assert active["status"] == "active"
    expected = dict(authored)
    expected["nodes"] = sorted(authored["nodes"], key=lambda node: node["id"])
    assert active["graph"] == expected, active
    assert active["outputs"] == {"tint": [1, 0.25, 0], "roughness": 0.5, "metallic": 0.25, "emissive": 0.2}, active
    assert call("get_app_state")["selected_save_ids"] == [b]
    assert call("get_timeline", save_id=a)["values"] == original_pose
    assert call("get_timeline", save_id=b)["values"] == other_pose
    assert read_graph(b)["graph"] is None
    shaded = {mode: render(camera, mode) for mode in modes}
    assert all(shaded[mode] != original[mode] for mode in modes), (original, shaded)

    scene, native = saved_scene()
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert json.loads(records[a]["material_graph"]) == expected and "material_graph" not in records[b]
    assert not call("get_app_state")["project_changed"]
    authored["nodes"].reverse()
    assert call("set_shader_graph", save_id=a, graph=authored)["graph"] == expected
    assert not call("get_app_state")["project_changed"]
    cycle = {"version": 1, "nodes": [{"id": 1, "op": "clamp01", "inputs": [1]}], "outputs": {"roughness": 1}}
    call("set_shader_graph", save_id=a, graph=cycle, error=True)
    call("set_shader_graph", save_id=camera, graph=authored, error=True)
    assert read_graph(a) == active and not call("get_app_state")["project_changed"]

    call("select_timelines", save_ids=[b])
    call("history_action", action="undo")
    assert read_graph(a)["graph"] is None and read_graph(b)["graph"] is None
    assert {mode: render(camera, mode) for mode in modes} == original
    call("history_action", action="redo")
    assert read_graph(a) == active and read_graph(b)["graph"] is None
    assert {mode: render(camera, mode) for mode in modes} == shaded

    copy_id = call("duplicate_timeline", save_id=a)["save_id"]
    assert copy_id not in (a, b, camera)
    assert read_graph(copy_id)["graph"] == expected
    blue = {"version": 1, "nodes": [{"id": 1, "op": "color", "value": [0, 0, 1]}], "outputs": {"tint": 1}}
    assert call("set_shader_graph", save_id=copy_id, graph=blue)["graph"] == blue
    assert read_graph(a) == active
    scene, native = saved_scene()
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert json.loads(records[copy_id]["material_graph"]) == blue
    call("project_action", action="open", path=str(scene))
    assert read_graph(copy_id)["graph"] == blue and read_graph(a) == active
    assert read_graph(b)["graph"] is None
    call("delete_timeline", save_id=copy_id)
    call("history_action", action="undo")
    assert read_graph(copy_id)["graph"] == blue and read_graph(a) == active
    call("history_action", action="redo")
    assert copy_id not in {entry["save_id"] for entry in call("list_timelines")["timelines"]}
    call("set_playback", marker=0, playing=False)
    assert {mode: render(camera, mode) for mode in modes} == shaded

    assert call("set_shader_graph", save_id=a, graph=None)["graph"] is None
    assert call("get_timeline", save_id=a)["values"] == original_pose
    assert {mode: render(camera, mode) for mode in modes} == original
    math = {"version": 3, "nodes": [
        {"id": 1, "op": "color", "value": [-2, -0.25, 0.5]},
        {"id": 2, "op": "absolute", "inputs": [1]},
        {"id": 3, "op": "color", "value": [1, 1, 0]},
        {"id": 4, "op": "minimum", "inputs": [2, 3]},
        {"id": 5, "op": "scalar", "value": 1},
        {"id": 6, "op": "scalar", "value": 2},
        {"id": 7, "op": "divide", "inputs": [5, 6]},
        {"id": 8, "op": "one_minus", "inputs": [7]},
        {"id": 9, "op": "scalar", "value": -0.25},
        {"id": 10, "op": "scalar", "value": 0.25},
        {"id": 11, "op": "maximum", "inputs": [9, 10]},
        {"id": 12, "op": "scalar", "value": -0.2},
        {"id": 13, "op": "absolute", "inputs": [12]}],
        "outputs": {"tint": 4, "roughness": 8, "metallic": 11, "emissive": 13}}
    call("select_timelines", save_ids=[b])
    math_active = call("set_shader_graph", save_id=a, graph=math)
    assert math_active["graph"] == math and math_active["outputs"] == active["outputs"]
    assert call("get_app_state")["selected_save_ids"] == [b]
    assert {mode: render(camera, mode) for mode in modes} == shaded
    assert call("get_timeline", save_id=a)["values"] == original_pose
    scene, native = saved_scene()
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert json.loads(records[a]["material_graph"]) == math and "material_graph" not in records[b]
    assert call("set_shader_graph", save_id=a, graph=math) == math_active
    for version in (1, 2):
        bad = dict(math, version=version)
        call("set_shader_graph", save_id=a, graph=bad, error=True)
    for node in ({"id": 6, "op": "scalar", "value": 0}, {"id": 6, "op": "color", "value": [1, 1, 1]}):
        bad = dict(math, nodes=[node if entry["id"] == 6 else entry for entry in math["nodes"]])
        call("set_shader_graph", save_id=a, graph=bad, error=True)
    assert read_graph(a) == math_active and not call("get_app_state")["project_changed"]
    call("history_action", action="undo")
    assert read_graph(a)["graph"] is None
    assert {mode: render(camera, mode) for mode in modes} == original
    call("history_action", action="redo")
    assert read_graph(a) == math_active
    assert {mode: render(camera, mode) for mode in modes} == shaded
    scene, native = saved_scene()
    call("project_action", action="open", path=str(scene))
    assert read_graph(a) == math_active and read_graph(b)["graph"] is None
    assert {mode: render(camera, mode) for mode in modes} == shaded
    assert call("set_shader_graph", save_id=a, graph=None)["graph"] is None
    assert {mode: render(camera, mode) for mode in modes} == original

    call("set_timeline_values", save_id=a, values={"RGB_MUL": "#ff4000", "ROUGHNESS": 0.5,
                                                  "METALLIC": 0.25, "EMISSIVE": 0.2})
    assert {mode: render(camera, mode) for mode in modes} == shaded
    scene, native = saved_scene()
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert "material_graph" not in records[a]

    future = '{"version":99,"nodes":[],"outputs":{}}'
    records[a]["material_graph"] = future
    future_path = Path(tmp) / "future-graph.miproject"
    future_path.write_text(json.dumps(native), encoding="utf-8")
    call("project_action", action="open", path=str(future_path))
    unavailable = read_graph(a)
    assert unavailable["status"] == "unavailable" and unavailable["graph"] is None, unavailable
    assert {mode: render(camera, mode) for mode in modes} == shaded
    _, native = saved_scene()
    records = {entry["id"]: entry for entry in native["timelines"]}
    assert records[a]["material_graph"] == future

print("shader graph changes actual standard/realistic pixels, matches legacy material inputs, preserves native V1/V3 history and project reload")
