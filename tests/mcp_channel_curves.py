import argparse
import base64
import json
import math
import struct
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="keyframe curve regression test for a disposable editor")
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
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if not error and not raw:
        return json.loads(result["content"][0]["text"])
    return result


def set_curve(tl, channel, frame=0, **kwargs):
    return call("set_keyframe_channel_curve", save_id=tl, frame=frame, channel=channel, **kwargs)


def authored(tl):
    return [{key: k[key] for key in k if key not in ("id", "selected")}
            for k in call("get_timeline", save_id=tl)["keyframes"]]


def pose(tl, frame):
    call("set_playback", marker=frame, playing=False)
    return call("get_timeline", save_id=tl)["values"]


def save_format(expected):
    path = Path(call("project_action", action="save")["path"])
    root = json.loads(path.read_text())
    assert root["format"] == expected, root["format"]
    return path, root


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-channel-curves-") as tmp:
    call("project_action", action="new", name="channel-curves", folder=tmp)
    target = call("create_object", type="cube", name="target")["save_id"]
    other = call("create_object", type="cube", name="other")["save_id"]
    channels = ["POS_X","POS_Y","POS_Z","ROT_X","ROT_Y","ROT_Z","SCA_X","SCA_Y","SCA_Z"]
    poses = [
        [0,10,20, 0,10,20, 1,2,3],
        [80,90,100, 80,90,100, 5,6,7],
        [120,140,160, 120,140,160, 7,8,9],
    ]
    for frame, values in zip((0,10,20), poses):
        call("add_keyframe", save_id=target, frame=frame, values=dict(zip(channels,values)))
        call("add_keyframe", save_id=other, frame=frame, values=dict(zip(channels,values)))
    baseline = authored(target)
    baseline_other = authored(other)
    plain_path, plain = save_format(38)
    assert "CHANNEL_CURVES" not in plain_path.read_text()
    assert call("get_app_state")["project_changed"] is False
    call("project_action", action="open", path=str(plain_path))
    assert authored(target) == baseline and authored(other) == baseline_other
    expected = [(a+b)/2 for a,b in zip(poses[0],poses[1])]
    p = pose(target, 5)
    assert [p[key] for key in channels] == expected
    for i, channel in enumerate(channels):
        y = i % 2
        result = set_curve(target, channel, ease_in=[.25,y], ease_out=[.75,y])
        assert result["changed"] and result["curve"] == [[.25,y],[.75,y]], result
        progress = .125 if y == 0 else .875
        expected[i] = poses[0][i] + (poses[1][i]-poses[0][i])*progress
        p = pose(target,5)
        assert [p[key] for key in channels] == expected, (channel,p,expected)
    original = authored(target)
    independent_expected = expected[:]
    assert authored(other) == baseline_other
    state = call("get_app_state")
    raw = call("get_timeline", save_id=target)
    for invalid in (
        {"channel":"POS_W", "frame":0, "ease_in":[.1,0], "ease_out":[.9,0]},
        {"channel":"POS_X", "frame":2, "ease_in":[.1,0], "ease_out":[.9,0]},
        {"channel":"POS_X", "frame":20, "ease_in":[.1,0], "ease_out":[.9,0]},
        {"channel":"POS_X", "frame":0, "ease_in":[-1,0], "ease_out":[.9,0]},
        {"channel":"POS_X", "frame":0, "ease_in":[.1,1000001], "ease_out":[.9,0]},
        {"channel":"POS_X", "frame":0, "clear":True, "ease_in":[.1,0]},
    ):
        call("set_keyframe_channel_curve", save_id=target, error=True, **invalid)
        assert call("get_app_state") == state
        assert call("get_timeline", save_id=target) == raw
    assert set_curve(target, "POS_X", ease_in=[.25,0], ease_out=[.75,0])["changed"] is False
    assert call("get_app_state") == state
    assert call("get_timeline", save_id=target) == raw

    assert set_curve(target, "POS_X", clear=True)["changed"]
    p = pose(target,5)
    cleared_expected = independent_expected[:]
    cleared_expected[0] = 40
    assert [p[key] for key in channels] == cleared_expected
    call("select_timelines", save_ids=[other])
    call("history_action", action="undo")
    assert authored(target) == original
    p = pose(target,5)
    assert [p[key] for key in channels] == independent_expected
    call("history_action", action="redo")
    p = pose(target,5)
    assert [p[key] for key in channels] == cleared_expected
    assert set_curve(target, "POS_X", ease_in=[.25,0], ease_out=[.75,0])["changed"]
    assert authored(target) == original

    duplicate = call("duplicate_timeline", save_id=target)["save_id"]
    assert duplicate != target and authored(duplicate) == original
    p = pose(duplicate,5)
    assert [p[key] for key in channels] == independent_expected
    assert set_curve(duplicate, "POS_X", clear=True)["changed"]
    p = pose(duplicate,5)
    assert [p[key] for key in channels] == cleared_expected
    assert authored(target) == original and authored(other) == baseline_other
    call("delete_timeline", save_id=duplicate)
    assert authored(target) == original and authored(other) == baseline_other

    path, root = save_format(40)
    call("project_action", action="open", path=str(path))
    assert authored(target) == original
    assert authored(other) == baseline_other
    p = pose(target,5)
    assert [p[key] for key in channels] == independent_expected
    assert not call("get_app_state")["project_changed"]

    malformed = json.loads(path.read_text())
    for tl in malformed["timelines"]:
        if tl["id"] == target:
            tl["keyframes"]["0"]["CHANNEL_CURVES"] = '{"POS_X":[[-1,0],[0.75,0]]}'
    bad = Path(tmp)/"malformed.miproject"
    bad.write_text(json.dumps(malformed))
    before = authored(target)
    call("project_action", action="open", path=str(bad), error=True)
    assert authored(target) == before

    clip = call("create_animation_layer_clip", save_id=other, name="linear", start_frame=0, end_frame=20)["clip_id"]
    layer = call("set_animation_layer", save_id=other, clip_id=clip, start_frame=0)["layer_id"]
    combined_path, combined = save_format(40)
    assert "animation_layers" in combined
    call("project_action", action="open", path=str(combined_path))
    assert authored(target) == original
    p = pose(target,5)
    assert [p[key] for key in channels] == independent_expected
    for channel in channels:
        assert set_curve(target, channel, clear=True)["changed"]
    assert authored(target) == baseline
    _, layer_only = save_format(39)
    assert "animation_layers" in layer_only
    call("remove_animation_layer", save_id=other, layer_id=layer)
    call("delete_animation_layer_clip", clip_id=clip)
    plain_again, final = save_format(38)
    assert "animation_layers" not in final and "CHANNEL_CURVES" not in plain_again.read_text()
    assert authored(target) == baseline and authored(other) == baseline_other
    call("project_action", action="new", name="channel-linear-exact", folder=tmp)
    target = call("create_object", type="cube", name="linear subject",
                  values={"POS_Z":8,"RGB_MUL":"#f04020"})["save_id"]
    camera = call("create_object", type="camera", name="linear preview",
                  values={"POS_X":10,"POS_Y":-48,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
    call("set_environment", ground_show=False, sky_clouds_show=False)
    for frame, x in ((0,10),(10000,1010)):
        call("add_keyframe", save_id=target, frame=frame, values={"POS_X":x})
    assert set_curve(target, "POS_X", ease_in=[.1,.1], ease_out=[.9,.9])["changed"]
    original_linear = authored(target)
    def rendered():
        result = call("render_camera_frame", raw=True, camera_save_id=camera, renderer="standard",
                      frame=1, width=320, height=180)
        image = base64.b64decode(result["content"][1]["data"], validate=True)
        assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", image[16:24]) == (320,180)
        return image
    def curve_x(frame):
        return pose(target,frame)["POS_X"]
    samples = (1,11,17,1234,9999)
    actual = [curve_x(frame) for frame in samples]
    expected = [10+frame/10 for frame in samples]
    curved_png = rendered()
    def de_casteljau(t):
        a,b,c = .1*t,.1+.8*t,.9+.1*t
        ab,bc = a+(b-a)*t,b+(c-b)*t
        return ab+(bc-ab)*t
    def old_progress(t):
        lo,hi,p = 0.,1.,.5
        for _ in range(10):
            x = de_casteljau(p)
            if abs(t-x)<.001:
                break
            if t>x: lo = p
            else: hi = p
            p = (lo+hi)*.5
        return de_casteljau(p)
    old = [10+1000*old_progress(frame/10000) for frame in samples]
    assert all(math.isclose(a,b,abs_tol=1e-4) for a,b in zip(actual,old)), (actual,old)
    assert abs(actual[0]-expected[0])>.4, (actual,expected)
    assert set_curve(target, "POS_X", clear=True)["changed"]
    assert all(math.isclose(curve_x(frame),value,abs_tol=1e-4) for frame,value in zip(samples,expected))
    assert rendered() != curved_png, "legacy linear override unexpectedly renders identically"
    print("native independent linear handle baseline approximates exact frame and changes rendered position",flush=True)
    call("project_action",action="new",name="channel-linear-finished",folder=tmp)
print("independent channel curves, native interpolation/history, version 38/39/40 persistence and malformed input verified")
