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
parser.add_argument("--revision", required=True)
parser.add_argument("--graphics", required=True)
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

def render(camera, renderer, transparent):
    state = call("get_app_state")
    result = call_raw("render_camera_frame", {
        "camera_save_id": camera, "renderer": renderer, "width": 320, "height": 180,
        "samples": 2, "frame": 0, "remove_background": transparent,
    })
    png = base64.b64decode(result["content"][1]["data"], validate=True)
    assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
    assert struct.unpack(">II", png[16:24]) == (320, 180)
    assert call("get_app_state") == state
    return hashlib.sha256(png).hexdigest()

assert call("get_app_state")["assets_ready"]
reports = []
with tempfile.TemporaryDirectory(prefix="minions-grade-neutral-") as tmp:
    call("project_action", action="new", name="grade neutral", folder=str(Path(tmp) / "scene"))
    camera = call("create_object", type="camera", name="neutral camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="red", values={"POS_Z": 8, "POS_Y": -16, "RGB_MUL": "#D04030"})
    call("create_object", type="cube", name="blue", values={"POS_Z": 8, "POS_Y": 16, "RGB_MUL": "#3060D0"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False,
         sky_time=45, sky_color="#7090A0", twilight=False, brightness=1)
    call("set_color_grading", tonemapper="aces", exposure=1, gamma=2.2)
    grade = call("get_color_grading")
    assert grade["tonemapper"] == "aces" and grade["exposure"] == 1 and grade["gamma"] == 2.2
    assert grade.get("warmth", 0) == 0
    call("set_playback", marker=0, playing=False)
    assert call("project_action", action="save")["saved"]

    configurations = (
        (0, 0, 1, 1),
        (0.8, 0, 1, 1),
        (0, 0.15, 1.4, 0.8),
        (0.8, -0.15, 1.4, 1.2),
    )
    for active in (False, True):
        if active:
            effect = call("add_camera_effect", camera_save_id=camera, effect="color_correction")
            assert effect["ok"] and effect["effect_save_id"]
            call("set_timeline_values", save_id=effect["effect_save_id"],
                 values={"CAM_FX_CONTRAST": 0.2, "CAM_FX_BRIGHTNESS": 0.05,
                         "CAM_FX_SATURATION": 0.6, "CAM_FX_VIBRANCE": 0.15})
            assert call("project_action", action="save")["saved"]
        for index, (warmth, lift, gamma, gain) in enumerate(configurations):
            grade = call("set_color_grading", warmth=warmth, lift=lift, grade_gamma=gamma, gain=gain)
            assert (grade["warmth"], grade["lift"], grade["grade_gamma"], grade["gain"]) == (warmth, lift, gamma, gain)
            colors = ("#FFFFFF", "#FFFFFF", "#FFFFFF") if index < 2 else ("#D08040", "#4080D0", "#80D040")
            grade = call("set_color_grading", lift_color=colors[0], grade_gamma_color=colors[1], gain_color=colors[2])
            assert tuple(grade[name] for name in ("lift_color", "grade_gamma_color", "gain_color")) == colors
            assert grade.get("contrast", 1) == 1 and grade.get("contrast_pivot", 0.5) == 0.5
            for renderer in ("standard", "realistic"):
                for transparent in (False, True):
                    hashes = [render(camera, renderer, transparent) for _ in range(2)]
                    assert hashes[0] == hashes[1], (active, warmth, lift, gamma, gain, renderer, transparent, hashes)
                    report = {"camera_correction": active, "warmth": warmth, "lift": lift,
                              "grade_gamma": gamma, "gain": gain, "rgb": colors, "renderer": renderer,
                              "transparent": transparent, "png_sha256": hashes[0]}
                    reports.append(report)
                    print("NEUTRAL_SHA " + json.dumps(report, sort_keys=True), flush=True)
assert len(reports) == 32
assert all(reports[i]["png_sha256"] != reports[i + 16]["png_sha256"] for i in range(16)), reports
for start in (0, 16):
    for offset in range(4):
        assert len({reports[start + offset + 4 * config]["png_sha256"] for config in range(4)}) == 4, reports
print("NEUTRAL_RESULT " + json.dumps({"revision": opts.revision, "graphics": opts.graphics,
                                               "results": reports}, sort_keys=True), flush=True)
print("32 neutral contrast, master/RGB and camera-correction PNG cases repeated exactly")
