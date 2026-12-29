import argparse
import base64
import json
from pathlib import Path
import struct
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="save and preview regression test for a disposable editor")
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
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if raw or error:
        return result
    return json.loads(result["content"][0]["text"])


def call_batch(*calls):
    global rid
    requests = []
    for name, args in calls:
        rid += 1
        requests.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                         "params": {"name": name, "arguments": args}})
    req = urllib.request.Request(url, json.dumps(requests).encode(),
                                 headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        replies = json.load(response)
    assert isinstance(replies, list) and len(replies) == len(requests), replies
    by_id = {reply["id"]: reply for reply in replies}
    results = []
    for request in requests:
        reply = by_id[request["id"]]
        assert "error" not in reply, reply
        result = reply["result"]
        assert not result.get("isError", False), (request, result)
        results.append(json.loads(result["content"][0]["text"]))
    return results


def assert_pose(state, x):
    expected = [x, 0, 0]
    assert all(abs(a - b) < 1e-6 for a, b in zip(state["world_pos"], expected)) and len(state["world_pos"]) == 3, state
    assert abs(state["values"].get("POS_X", 0) - x) < 1e-6, state


def preview(path, camera, **kwargs):
    result = call("render_camera_frame", camera_save_id=camera, width=96, height=64,
                  save_path=str(path), raw=True, **kwargs)
    meta = json.loads(result["content"][0]["text"])
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image == path.read_bytes()
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a"))
    assert struct.unpack(">II", image[16:24]) == (96, 64), meta
    return meta


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-mcp-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="save-preview", folder=tmp)
    cam = call("create_object", type="camera", name="preview camera")["save_id"]
    cube = call("create_object", type="cube", name="preview cube")["save_id"]
    poses = call_batch(
        ("set_playback", {"marker": 0, "playing": False}),
        ("add_keyframe", {"save_id": cube, "frame": 0, "values": {"POS_X": 0, "TRANSITION": "linear"}}),
        ("add_keyframe", {"save_id": cube, "frame": 10, "values": {"POS_X": 20}}),
        ("set_playback", {"marker": 0}),
        ("get_timeline", {"save_id": cube}),
        ("set_playback", {"marker": 5}),
        ("get_timeline", {"save_id": cube}),
        ("set_playback", {"marker": 10}),
        ("get_timeline", {"save_id": cube}),
        ("set_playback", {"marker": 0}),
        ("get_timeline", {"save_id": cube}),
    )
    for index, marker, x in ((4, 0, 0), (6, 5, 10), (8, 10, 20), (10, 0, 0)):
        assert poses[index - 1]["timeline_marker"] == marker, poses[index - 1]
        assert_pose(poses[index], x)
    app = call("get_app_state")
    assert app["project_changed"]
    failure = call("project_action", action="save", path=str(root / "missing" / "scene.miproject"), error=True)
    assert call("get_app_state")["project_changed"], failure
    saved = call("project_action", action="save")
    path = Path(saved["path"])
    assert saved["saved"] and path.is_file() and path.parent == root, saved
    saved_data = path.read_bytes()
    assert saved_data.startswith(b"{")
    assert not call("get_app_state")["project_changed"]
    call("rename_timeline", save_id=cube, new_name="renamed cube")
    call("project_action", action="save", path=str(root), error=True)
    assert path.read_bytes() == saved_data
    assert call("get_app_state")["project_changed"]

    alias = root / "copy.miproject"
    copy = call("project_action", action="save", path=str(alias))
    assert copy["saved"] and alias.is_file(), copy
    assert alias.read_bytes() != saved_data
    json.loads(alias.read_text(encoding="utf-8"))
    assert path.read_bytes() == saved_data
    app = call("get_app_state")
    assert app["project_changed"] and Path(app["project_file"]) == path, app
    call("project_action", action="save", path=str(root / "missing" / "copy.miproject"), error=True)
    assert path.read_bytes() == saved_data and call("get_app_state")["project_changed"]
    normalized = str(path.parent) + "/./" + path.name
    saved = call("project_action", action="save", path=normalized)
    assert saved["saved"] and not call("get_app_state")["project_changed"], saved
    assert path.read_bytes() != saved_data and Path(call("get_app_state")["project_file"]) == path

    app = call("get_app_state")
    cube_state = call("get_timeline", save_id=cube)
    assert app["timeline_marker"] == 0
    assert_pose(cube_state, 0)

    def assert_restored():
        assert call("get_app_state") == app
        actual = call("get_timeline", save_id=cube)
        assert_pose(actual, 0)
        assert actual["world_pos"] == cube_state["world_pos"], actual
        assert actual["values"] == cube_state["values"], actual

    out = root / "preview.png"
    meta = preview(out, cam, renderer="quick", frame=10)
    assert meta["frame"] == 10
    assert_restored()

    meta = preview(out, cam, renderer="realistic", frame=10, samples=2)
    assert meta["samples"] == 2, meta
    assert_restored()

    call("render_camera_frame", camera_save_id=cam, renderer="quick", frame=5,
         width=96, height=64, save_path=str(root), error=True)
    assert_restored()
    print("save and preview regression checks passed")
