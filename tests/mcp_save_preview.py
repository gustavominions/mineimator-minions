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
    call("add_keyframe", save_id=cube, frame=0, values={"POS_X": 0})
    call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 20})
    call("set_playback", marker=0)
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

    app = call("get_app_state")
    cube_state = call("get_timeline", save_id=cube)

    out = root / "preview.png"
    meta = preview(out, cam, renderer="quick", frame=10)
    assert meta["frame"] == 10

    meta = preview(out, cam, renderer="realistic", frame=10, samples=2)
    assert meta["samples"] == 2, meta

    call("render_camera_frame", camera_save_id=cam, renderer="quick", frame=5,
         width=96, height=64, save_path=str(root), error=True)
    assert call("get_app_state") == app
    actual_cube = call("get_timeline", save_id=cube)
    assert actual_cube["world_pos"] == cube_state["world_pos"], actual_cube
    assert actual_cube["values"] == cube_state["values"], actual_cube
    print("save and preview regression checks passed")
