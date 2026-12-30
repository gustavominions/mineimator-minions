import argparse
import base64
import hashlib
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def raw(name, args, error=False):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError")) == error, (name, args, result)
    return result


def call(name, /, **args):
    return json.loads(raw(name, args)["content"][0]["text"])


def pivot(sid, **args):
    return call("set_rotation_pivot", save_id=sid, **args)


def render(camera):
    result = raw("render_camera_frame", {
        "camera_save_id": camera, "renderer": "standard", "width": 320, "height": 180,
        "samples": 2, "frame": 10
    })
    return hashlib.sha256(base64.b64decode(result["content"][1]["data"], validate=True)).hexdigest()


def location(sid):
    return call("get_timeline", save_id=sid)["world_pos"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-pivot-") as tmp:
    call("project_action", action="new", name="pivot", folder=tmp)
    camera = call("create_object", type="camera", name="pivot camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    shape = call("create_object", type="cube", name="pivot cube", values={
        "POS_Z": 8, "RGB_MUL": "#D04030"
    })["save_id"]
    unrelated = call("create_object", type="cube", name="unrelated", values={
        "POS_Y": 24, "POS_Z": 8, "RGB_MUL": "#3060D0"
    })["save_id"]
    child = call("create_object", type="cube", name="attached", parent_save_id=shape,
                 values={"POS_Y": 8, "POS_Z": 10, "SCA_X": .25, "SCA_Y": .25, "SCA_Z": .25})["save_id"]
    call("add_keyframe", save_id=shape, frame=0, values={"ROT_Z": 0})
    call("add_keyframe", save_id=shape, frame=10, values={"ROT_Z": 35})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45)
    call("set_playback", marker=10, playing=False)
    assert pivot(shape)["supported"] and pivot(shape)["template_pivot_available"]
    assert not pivot(camera)["supported"]
    pivot(shape, enabled=False)
    baseline = pivot(shape)
    assert not baseline["enabled"]
    original_other = pivot(unrelated)
    original_pos, child_pos = location(shape), location(child)
    original_keys = call("get_timeline", save_id=shape)["keyframes"]
    point = [baseline["position"][0], baseline["position"][1] + 14, baseline["position"][2] + 8]
    call("select_timelines", save_ids=[unrelated])
    saved = call("project_action", action="save")
    assert saved["saved"]
    clean = call("get_app_state")
    original_native_keys = next(t for t in json.loads(Path(saved["path"]).read_bytes())["timelines"] if t["id"] == shape)["keyframes"]
    before = render(camera)

    for invalid in ({"position": [1, 2]}, {"position": [1, "2", 3]}, {"position": [1, 2, 3], "enabled": False},
                    {"enabled": 1}, {"position": [1e100, 0, 0]}):
        raw("set_rotation_pivot", {"save_id": shape, **invalid}, error=True)
        assert pivot(shape) == baseline
        assert call("get_app_state") == clean
    raw("set_rotation_pivot", {"save_id": camera, "position": [0, 0, 1]}, error=True)
    assert pivot(shape, enabled=False) == baseline
    assert call("get_app_state") == clean

    changed = pivot(shape, position=point)
    assert changed["enabled"] and changed["position"] == point and changed["effective_position"] == point
    assert pivot(unrelated) == original_other
    assert location(shape) == original_pos and location(child) == child_pos
    assert call("get_timeline", save_id=shape)["keyframes"] == original_keys
    scene = {t["save_id"]: t for t in call("list_timelines")["timelines"]}
    assert scene[unrelated]["selected"] and not scene[shape]["selected"]
    after = render(camera)
    assert before != after

    assert call("history_action", action="undo")["ok"]
    inactive = pivot(shape)
    assert not inactive["enabled"] and inactive["position"] == point
    assert inactive["effective_position"] == baseline["effective_position"]
    assert render(camera) == before
    assert call("history_action", action="undo")["ok"]
    assert pivot(shape) == baseline
    assert call("history_action", action="redo")["ok"]
    assert pivot(shape) == inactive
    assert call("history_action", action="redo")["ok"]
    assert pivot(shape) == changed and render(camera) == after

    assert call("project_action", action="save")["saved"]
    path = Path(saved["path"])
    native = next(t for t in json.loads(path.read_bytes())["timelines"] if t["id"] == shape)
    assert native["rot_point_custom"] and native["rot_point"] == [point[0], point[2], point[1]], native
    assert native["keyframes"] == original_native_keys, (original_native_keys, native["keyframes"])
    assert call("project_action", action="open", path=str(path))["loaded"]
    call("set_playback", marker=10, playing=False)
    assert pivot(shape) == changed and pivot(unrelated) == original_other
    assert location(shape) == original_pos and location(child) == child_pos
    reopened_keys = call("get_timeline", save_id=shape)["keyframes"]
    def semantic_keys(keys):
        return [{k: v for k, v in key.items() if k not in ("id", "selected")} for key in keys]
    assert semantic_keys(reopened_keys) == semantic_keys(original_keys), (original_keys, reopened_keys)
    assert render(camera) == after

print("native rotation pivot: geometry PNG changes, transform and hierarchy invariant, selection-independent history, validation and save/reopen passed")
