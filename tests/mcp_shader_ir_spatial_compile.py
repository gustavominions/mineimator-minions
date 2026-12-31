import argparse
import json
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native spatial shader IR compiler regression")
parser.add_argument("--disposable-editor", type=int, required=True)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return json.loads(result["content"][0]["text"])


with tempfile.TemporaryDirectory(prefix="minions-spatial-ir-") as tmp:
    assert call("get_app_state")["assets_ready"]
    call("project_action", action="new", name="spatial-ir", folder=tmp)
    shape = call("create_object", type="cube", name="spatial-ir-cube")["save_id"]
    ends = [{"id": 1, "op": "color", "value": [0, 1 / 255, 2 / 255]},
            {"id": 2, "op": "color", "value": [1, 254 / 255, 3 / 255]}]
    cases = [
        ({"version": 2, "nodes": ends + [{"id": 3, "op": "uv_checker", "cells": 3},
             {"id": 4, "op": "mix", "inputs": [1, 2, 3]}], "outputs": {"tint": 4}},
         "floor(fract(vUv) * 3.000000)", "floor(frac(vUv) * 3.000000)"),
        ({"version": 4, "nodes": ends + [{"id": 3, "op": "uv_gradient", "axis": "u", "steps": 3,
             "inputs": [1, 2]}], "outputs": {"tint": 3}},
         "floor((numerator + 1.000000) / 2.000000) / 255.0",
         "floor((numerator + 1.000000) / 2.000000) / 255.0"),
        ({"version": 8, "nodes": ends + [{"id": 3, "op": "uv_stripes", "axis": "u", "cells": 3,
             "inputs": [1, 2]}], "outputs": {"tint": 3}},
         "min(5.000000, floor(local * 6.000000))",
         "min(5.000000, floor(local * 6.000000))"),
    ]
    for graph, expected_glsl, expected_hlsl in cases:
        active = call("set_shader_graph", save_id=shape, graph=graph)
        assert active["graph"] == graph, active
        state = call("get_app_state")
        ir = call("compile_shader_graph_ir", save_id=shape, target="both", verify_gpu=True)
        assert ir["save_id"] == shape and ir["gpu_backend"] == "opengl" and ir["gpu_verified"] is True, ir
        assert expected_glsl in ir["glsl"] and expected_hlsl in ir["hlsl"], ir
        if graph["version"] != 2:
            assert "float local = fract(vUv.x)" in ir["glsl"], ir
            assert "float local = frac(vUv.x)" in ir["hlsl"], ir
        assert call("get_shader_graph", save_id=shape)["graph"] == graph
        assert call("get_app_state") == state
    call("project_action", action="save")
print("native OpenGL spatial checker ramp and stripe generated fragments compiled", flush=True)
