import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native camera lens and framing regression")
parser.add_argument("--disposable-editor", required=True, type=int)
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


def render(camera, mode, frame):
    args = {"camera_save_id": camera, "renderer": mode, "frame": frame, "width": 192, "height": 128}
    if mode == "realistic":
        args["samples"] = 2
    result = call("render_camera_frame", raw=True, **args)
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", image[16:24]) == (192, 128)
    return hashlib.sha256(image).hexdigest()


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-camera-focus-") as tmp:
    call("project_action", action="new", name="camera-focus", folder=tmp)
    camera = call("create_object", type="camera", name="main camera",
                  values={"POS_X": -80, "POS_Y": 0, "POS_Z": 8,
                          "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 90, "CAM_FOV": 45})["save_id"]
    parent = call("create_object", type="folder", name="target parent",
                  values={"POS_X": 20, "POS_Y": 20, "POS_Z": 8})["save_id"]
    target = call("create_object", type="cube", name="focus target", parent_save_id=parent,
                  values={"RGB_MUL": "#ff4030"})["save_id"]
    near = call("create_object", type="cube", name="near subject",
                values={"POS_X": -36, "POS_Y": -16, "POS_Z": 8, "RGB_MUL": "#20dd80"})["save_id"]
    behind = call("create_object", type="cube", name="behind camera", values={"POS_X": -100})["save_id"]
    call("set_environment", ground_show=False, sky_clouds_show=False)
    args = {"camera_save_id": camera, "target_save_id": target}
    call("set_camera_focus_target", error=True, **args)
    effect = call("add_camera_effect", camera_save_id=camera, effect="dof",
                  values={"CAM_FX_DOF_DEPTH": 44, "CAM_FX_DOF_RANGE": 3,
                          "CAM_FX_DOF_FADE_SIZE": 4, "CAM_FX_DOF_BLUR_SIZE": 0.08})["effect_save_id"]
    call("set_timeline_values", save_id=effect, frame=10, values={"CAM_FX_DOF_DEPTH": 44})
    call("set_playback", marker=10, playing=False)
    call("select_timelines", save_ids=[near])
    target_timeline = call("get_timeline", save_id=target)
    assert target_timeline["world_pos"] == [20, 20, 8], target_timeline
    before = call("get_timeline", save_id=effect)
    camera_before = call("get_timeline", save_id=camera)
    modes = ("standard", "realistic")
    original = {mode: render(camera, mode, 10) for mode in modes}
    saved = call("project_action", action="save")
    assert saved["saved"]
    app = call("get_app_state")
    assert not app["project_changed"]
    reading = call("get_camera_focus_target", **args)
    assert reading["frame"] == 10 and reading["depth"] == 100 and abs(reading["optical_depth"] - 100) < 1e-9 and reading["previous_depth"] == 44, reading
    assert not reading["changed"] and call("get_app_state") == app
    for invalid in ({"target_save_id": behind}, {"target_save_id": effect},
                    {"target_save_id": camera}, {"camera_save_id": near}, {"target_save_id": 123}):
        call("set_camera_focus_target", error=True, **dict(args, **invalid))
        assert call("get_app_state") == app
        assert call("get_timeline", save_id=effect) == before
    actual = call("set_camera_focus_target", **args)
    assert actual["changed"] and actual["depth"] == 100
    after = call("get_timeline", save_id=effect)
    assert after["keyframe_count"] == before["keyframe_count"]
    for old, new in zip(before["keyframes"], after["keyframes"]):
        assert old["id"] == new["id"] and old["frame"] == new["frame"] and old["curve"] == new["curve"]
        expected = dict(old["values"])
        if old["frame"] == 10:
            expected["CAM_FX_DOF_DEPTH"] = 100
        assert new["values"] == expected, (old, new)
    assert call("get_timeline", save_id=camera) == camera_before
    state = call("get_app_state")
    assert state["selected_save_ids"] == app["selected_save_ids"] and state["timeline_marker"] == app["timeline_marker"] and state["project_changed"]
    focused = {mode: render(camera, mode, 10) for mode in modes}
    assert all(focused[mode] != original[mode] for mode in modes), (original, focused)
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert not call("set_camera_focus_target", **args)["changed"] and not call("get_app_state")["project_changed"]
    call("select_timelines", save_ids=[target])
    call("history_action", action="undo")
    assert call("get_camera_focus_target", **args)["previous_depth"] == 44
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("history_action", action="redo")
    assert call("get_camera_focus_target", **args)["previous_depth"] == 100
    assert {mode: render(camera, mode, 10) for mode in modes} == focused
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    call("set_playback", marker=10, playing=False)
    assert call("get_camera_focus_target", **args)["previous_depth"] == 100
    assert {mode: render(camera, mode, 10) for mode in modes} == focused
    call("set_timeline_values", save_id=effect, frame=10, values={"CAM_FX_DOF_DEPTH": 44})
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("set_timeline_values", save_id=effect, frame=10, values={"CAM_FX_DOF_DEPTH": 100})
    assert {mode: render(camera, mode, 10) for mode in modes} == focused
    call("set_playback", marker=9, playing=False)
    call("set_camera_focus_target", error=True, **args)
    call("set_playback", marker=10, playing=False)
    shake = call("add_camera_effect", camera_save_id=camera, effect="shake")["effect_save_id"]
    call("set_playback", marker=10, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    app = call("get_app_state")
    before = call("get_timeline", save_id=effect)
    call("set_camera_focus_target", error=True, **args)
    assert call("get_app_state") == app and call("get_timeline", save_id=effect) == before

print("native camera optical focus, direct render parity, history and persistence passed", flush=True)
