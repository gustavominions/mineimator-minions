import argparse
import base64
import json
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native per-renderer preset selection regression for a disposable editor")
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
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if raw or error else json.loads(result["content"][0]["text"])


presets = {
    "performance.mirender": {
        "standard": {"ssao": False, "shadows_sun_buffer_size": 512, "shadows_spot_buffer_size": 256},
        "realistic": {"samples": 12, "shadows_sun_buffer_size": 512, "reflections": False},
    },
    "balanced.mirender": {
        "standard": {"ssao": True, "shadows_sun_buffer_size": 2048, "shadows_spot_buffer_size": 512},
        "realistic": {"samples": 24, "shadows_sun_buffer_size": 2048, "reflections": True},
    },
}


def assert_preset(section, name, renderer):
    expected = presets[name][renderer]
    assert {key: section[key] for key in expected} == expected, (name, renderer, section)


def opposite(section, renderer):
    return next(name for name, expected in presets.items()
                if any(section[key] != value for key, value in expected[renderer].items()))


def save_render():
    saved = call("project_action", action="save")
    assert saved["saved"], saved
    scene = Path(saved["path"])
    settings = json.loads(scene.read_text(encoding="utf-8"))["render"]
    return scene, {key: settings[key] for key in ("standard", "realistic")}


assert call("get_app_state")["assets_ready"]
assert set(presets) <= set(call("project_action", action="list_presets")["presets"])
with tempfile.TemporaryDirectory(prefix="minions-render-preset-") as tmp:
    call("project_action", action="new", name="render-preset", folder=tmp)
    scene, baseline = save_render()

    state = call("get_app_state")
    assert not state["project_changed"], state
    mirror = state["project_render_planar_mirrors"]
    call("set_render_settings", preset="missing.mirender", planar_mirrors=not mirror, error=True)
    call("set_render_settings", preset="performance.mirender", renderer="quick", error=True)
    state = call("get_app_state")
    assert not state["project_changed"] and state["project_render_planar_mirrors"] == mirror, state
    _, unchanged = save_render()
    assert unchanged == baseline, (unchanged, baseline)

    first = opposite(baseline["standard"], "standard")
    assert call("set_render_settings", preset=first)["project_changed"]
    _, selected = save_render()
    assert_preset(selected["standard"], first, "standard")
    assert selected["realistic"] == baseline["realistic"], selected

    realistic = opposite(selected["realistic"], "realistic")
    assert call("set_render_settings", preset=realistic, renderer="realistic")["project_changed"]
    _, second = save_render()
    assert second["standard"] == selected["standard"], second
    assert_preset(second["realistic"], realistic, "realistic")

    standard = opposite(second["standard"], "standard")
    assert call("set_render_settings", preset=standard, renderer="standard")["project_changed"]
    _, third = save_render()
    assert_preset(third["standard"], standard, "standard")
    assert third["realistic"] == second["realistic"], third

    assert call("set_render_settings", preset=first)["project_changed"]
    _, fourth = save_render()
    assert_preset(fourth["standard"], first, "standard")
    assert fourth["realistic"] == third["realistic"], fourth
    assert call("project_action", action="open", path=str(scene))["loaded"]
    _, reopened = save_render()
    assert reopened == fourth, (reopened, fourth)

    camera = call("create_object", type="camera", name="preset-preview")["save_id"]
    for renderer, expected_samples in (("standard", 1), ("realistic", presets[realistic]["realistic"]["samples"])):
        result = call("render_camera_frame", raw=True, camera_save_id=camera,
                      renderer=renderer, frame=0, width=64, height=64)
        meta = json.loads(result["content"][0]["text"])
        image = base64.b64decode(result["content"][1]["data"], validate=True)
        assert meta["samples"] == expected_samples, (renderer, expected_samples, meta)
        assert image.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II", image[16:24]) == (64, 64), meta

print("native preset filename, fallback renderer, explicit selection, persistence and actual render samples verified")
