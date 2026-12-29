import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call_raw(name, args=None, error=False):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args or {}}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError")) == error, result
    return result

def call(name, /, **args):
    return json.loads(call_raw(name, args)["content"][0]["text"])

def grade():
    result = call("get_color_grading")
    assert result["scope"] == "project"
    assert result["tonemappers"] == ["none", "reinhard", "aces", "uchimura", "lottes",
                                     "hable", "gt7_curve", "pbr_neutral", "agx", "agx_punchy"]
    assert result["tonemapper"] in result["tonemappers"]
    return result

def controls(result):
    return {k: result[k] for k in ("tonemapper", "exposure", "gamma")}

def render(camera):
    state = call("get_app_state")
    images = {}
    for renderer in ("standard", "realistic"):
        result = call_raw("render_camera_frame", {
            "camera_save_id": camera, "renderer": renderer, "width": 320, "height": 180,
            "samples": 2, "frame": 0
        })
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", png[16:24]) == (320, 180)
        images[renderer] = hashlib.sha256(png).hexdigest()
    assert call("get_app_state") == state
    return images

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-project-grading-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="grading", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="grading camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="grading red", values={"POS_Z": 8, "POS_Y": -14, "RGB_MUL": "#D04030"})
    call("create_object", type="cube", name="grading blue", values={"POS_Z": 8, "POS_Y": 14, "RGB_MUL": "#3060D0"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45)
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    path = saved["path"]
    baseline = grade()
    before = render(camera)
    clean = call("get_app_state")
    assert not clean["project_changed"]
    assert call("set_color_grading", **controls(baseline)) == baseline
    assert call("set_color_grading") == baseline
    assert call("get_app_state") == clean

    for invalid in ({"exposure": 0.5, "tonemapper": "nonexistent"}, {"exposure": -1},
                    {"gamma": -1}, {"gamma": "2"}, {"tonemapper": 1}, {"saturation": 1}):
        call_raw("set_color_grading", invalid, error=True)
        assert grade() == baseline
        assert call("get_app_state") == clean
    assert render(camera) == before

    exposure = 0.5 if baseline["exposure"] != 0.5 else 0.75
    changed = call("set_color_grading", exposure=exposure)
    assert changed["exposure"] == exposure and changed["gamma"] == baseline["gamma"]
    assert call("get_app_state")["project_changed"]
    after = render(camera)
    assert all(after[renderer] != before[renderer] for renderer in before)
    assert call("history_action", action="undo")["ok"]
    assert grade() == baseline
    assert render(camera) == before
    assert call("history_action", action="redo")["ok"]
    assert grade() == changed
    assert render(camera) == after

    mapper = "aces" if baseline["tonemapper"] != "aces" else "agx"
    expected = call("set_color_grading", tonemapper=mapper, gamma=1.8)
    assert expected["tonemapper"] == mapper and expected["gamma"] == 1.8 and expected["exposure"] == exposure
    final_images = render(camera)
    assert all(final_images[renderer] != before[renderer] for renderer in before)
    assert call("project_action", action="save")["saved"]
    assert not call("get_app_state")["project_changed"]
    assert call("project_action", action="open", path=path)["loaded"]
    assert grade() == expected
    assert render(camera) == final_images
    assert call("set_color_grading", **controls(baseline)) == baseline
    assert render(camera) == before
    assert call("project_action", action="save")["saved"]
    assert not call("get_app_state")["project_changed"]
    call("project_action", action="new", name="grading reset", folder=str(root / "reset"))
    assert grade() == baseline

print("project grading: exact defaults, atomic validation, native undo/redo, save/reopen, reset and Standard/Realistic PNG parity")
