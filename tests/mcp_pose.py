import argparse
import copy
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native reusable model rotation pose regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def capture(sid):
    return call("capture_pose", save_id=sid)["pose"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-pose-") as directory:
    call("project_action", action="new", name="pose", folder=directory)
    source = call("create_object", type="character", name="source")["save_id"]
    target = call("create_object", type="character", name="target")["save_id"]
    cube = call("create_object", type="cube", name="not-a-rig")["save_id"]
    call("set_playback", playing=False, marker=0)
    original = capture(source)
    assert original == capture(target), original
    assert original["version"] == 1 and original["model"] and original["parts"]
    assert call("project_action", action="save")["saved"]
    assert not call("get_app_state")["project_changed"]
    call("capture_pose", save_id=cube, error=True)
    bad = copy.deepcopy(original)
    bad["model"] += "-wrong"
    call("apply_pose", save_id=target, pose=bad, frame=5, error=True)
    bad = copy.deepcopy(original)
    first = next(iter(bad["parts"]))
    bad["parts"][first]["rotation"] = [1, "bad", 3]
    call("apply_pose", save_id=target, pose=bad, frame=5, error=True)
    bad = copy.deepcopy(original)
    bad["parts"][first]["parent"] = "-wrong"
    call("apply_pose", save_id=target, pose=bad, frame=5, error=True)
    assert capture(target) == original
    assert not call("get_app_state")["project_changed"]

    posed = copy.deepcopy(original)
    posed["parts"][first]["rotation"] = [12, 23, 34]
    result = call("apply_pose", save_id=source, pose=posed, frame=0)
    assert set(result["completed"]) == posed["parts"].keys(), result
    call("set_playback", marker=0)
    actual = capture(source)
    assert actual == posed, actual
    assert capture(target) == original

    result = call("apply_pose", save_id=target, pose=actual, frame=12)
    assert set(result["completed"]) == posed["parts"].keys(), result
    call("set_playback", marker=12)
    assert capture(target) == actual
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    call("set_playback", marker=12)
    assert capture(target) == actual
    print("pose transfer and save/reopen passed")
