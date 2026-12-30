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


def lens(camera, frame=None, gate=24):
    args = {"camera_save_id": camera, "sensor_height_mm": gate}
    if frame is not None:
        args["frame"] = frame
    return call("get_camera_lens", **args)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-camera-lens-") as tmp:
    call("project_action", action="new", name="camera-lens", folder=tmp)
    camera = call("create_object", type="camera", name="main camera",
                  values={"POS_X": -80, "POS_Y": 0, "POS_Z": 8,
                          "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 90, "CAM_FOV": 45})["save_id"]
    other = call("create_object", type="camera", name="other camera",
                 values={"POS_X": -80, "POS_Y": 32, "POS_Z": 8,
                         "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 90, "CAM_FOV": 60})["save_id"]
    cube = call("create_object", type="cube", name="subject",
                values={"POS_Z": 8, "RGB_MUL": "#ff4030"})["save_id"]
    call("create_object", type="cube", name="framing subject",
         values={"POS_Y": 24, "POS_Z": 8, "RGB_MUL": "#20dd80"})
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_timeline_values", save_id=camera, frame=10, values={"CAM_FOV": 45})
    call("set_playback", marker=0, playing=False)
    call("select_timelines", save_ids=[other])
    before_camera = call("get_timeline", save_id=camera)
    before_other = call("get_timeline", save_id=other)
    before = lens(camera, 10)
    assert before["vertical_fov"] == 45 and before["frame"] == 10 and before["keyframe"]
    assert before["width"] > 0 and before["height"] > 0
    expected_horizontal = math.degrees(2 * math.atan(math.tan(math.radians(22.5)) * before["width"] / before["height"]))
    assert abs(before["horizontal_fov"] - expected_horizontal) < 1e-10
    assert abs(lens(camera, 10, 12)["focal_length_mm"] * 2 - before["focal_length_mm"]) < 1e-10
    modes = ("standard", "realistic")
    original = {mode: render(camera, mode, 0) for mode in modes}
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    saved = call("project_action", action="save")
    assert saved["saved"]
    app = call("get_app_state")
    assert not app["project_changed"]

    args = {"camera_save_id": camera, "frame": 10, "focal_length_mm": 35, "sensor_height_mm": 24}
    for invalid in ({"frame": 9}, {"focal_length_mm": 0}, {"focal_length_mm": 0.0001},
                    {"sensor_height_mm": 0}, {"sensor_height_mm": "24"}, {"camera_save_id": cube}):
        call("set_camera_lens", error=True, **dict(args, **invalid))
        assert call("get_app_state") == app
        assert call("get_timeline", save_id=camera) == before_camera
        assert call("get_timeline", save_id=other) == before_other
    call("get_camera_lens", camera_save_id=camera, frame=9, error=True)

    active = call("set_camera_lens", **args)
    assert active["changed"] and active["vertical_fov"] == 37.84929 and active["requested_focal_length_mm"] == 35
    assert abs(active["focal_length_mm"] - 35) < 1e-5
    assert lens(camera)["vertical_fov"] == 45
    assert lens(camera, 10)["vertical_fov"] == 37.84929
    assert call("get_timeline", save_id=other) == before_other
    state = call("get_app_state")
    assert state["selected_save_ids"] == app["selected_save_ids"] and state["timeline_marker"] == app["timeline_marker"]
    assert state["project_changed"]
    after_camera = call("get_timeline", save_id=camera)
    assert after_camera["keyframe_count"] == before_camera["keyframe_count"]
    for old, new in zip(before_camera["keyframes"], after_camera["keyframes"]):
        assert old["id"] == new["id"] and old["frame"] == new["frame"] and old["curve"] == new["curve"]
        expected = dict(old["values"])
        if old["frame"] == 10:
            expected["CAM_FOV"] = 37.84929
        assert new["values"] == expected, (old, new)
    shaded = {mode: render(camera, mode, 10) for mode in modes}
    assert all(shaded[mode] != original[mode] for mode in modes)
    assert {mode: render(camera, mode, 0) for mode in modes} == original
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert not call("set_camera_lens", **args)["changed"] and not call("get_app_state")["project_changed"]
    call("select_timelines", save_ids=[cube])
    call("history_action", action="undo")
    assert lens(camera, 10)["vertical_fov"] == 45
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("select_timelines", save_ids=[other])
    call("history_action", action="redo")
    assert lens(camera, 10)["vertical_fov"] == 37.84929
    assert {mode: render(camera, mode, 10) for mode in modes} == shaded
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    assert lens(camera, 10)["vertical_fov"] == 37.84929
    assert lens(other, 0)["vertical_fov"] == 60
    assert {mode: render(camera, mode, 10) for mode in modes} == shaded
    assert {mode: render(camera, mode, 0) for mode in modes} == original
    call("set_timeline_values", save_id=camera, frame=10, values={"CAM_FOV": 45})
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("set_timeline_values", save_id=camera, frame=10, values={"CAM_FOV": 37.84929})
    assert {mode: render(camera, mode, 10) for mode in modes} == shaded

print("camera lens framing exact native FOV, history, keyframe isolation and project reload")
