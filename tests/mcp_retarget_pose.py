import argparse
import copy
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native retarget pose regression")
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
    if error is None:
        return result
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def capture(sid):
    return call("capture_pose", save_id=sid)["pose"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-retarget-") as directory:
    call("project_action", action="new", name="retarget", folder=directory)
    source = call("create_object", type="character", name="source")["save_id"]
    target = call("create_object", type="character", name="target", values={"POS_X": 30})["save_id"]
    unrelated = call("create_object", type="cube", name="unrelated")["save_id"]
    call("set_playback", marker=0, playing=False)
    original = capture(source)
    assert original == capture(target)
    pose = copy.deepcopy(original)
    names = list(pose["parts"])
    assert len(names) >= 4
    for idx, name in enumerate(names):
        pose["parts"][name]["rotation"] = [idx + 5, idx + 10, idx + 15]
    call("apply_pose", save_id=source, pose=pose, frame=0)
    call("set_playback", marker=0, playing=False)
    assert capture(source) == pose and capture(target) == original
    parts = call("mirror_pose", save_id=target, pose=original)["part_save_ids"]
    locked = parts[names[-1]]
    call("set_timeline_flags", save_id=locked, lock=True)
    call("select_timelines", save_ids=[unrelated])
    saved = call("project_action", action="save")
    before = call("get_app_state")
    source_bytes = Path(saved["path"]).read_bytes()
    def keys():
        return {name: call("get_timeline", save_id=sid)["keyframes"] for name, sid in parts.items()}
    original_keys = keys()
    print("native retarget source pose and locked target authored before edit verified", flush=True)
    response = call("retarget_pose", source_save_id=source, target_save_id=target, error=None)
    untouched = keys() == original_keys
    locked_untouched = keys()[names[-1]] == original_keys[names[-1]]
    if not response.get("isError", False) or not untouched:
        print("native retarget baseline observed", "is_error", response.get("isError", False),
              "authored_unchanged", untouched, "locked_unchanged", locked_untouched, flush=True)
    assert response.get("isError", False) and untouched and locked_untouched, "native retarget locked rig not rejected without mutation"
    assert keys() == original_keys and capture(source) == pose and capture(target) == original
    assert call("get_app_state") == before and Path(saved["path"]).read_bytes() == source_bytes
    call("retarget_pose", source_save_id=source, target_save_id=source, error=True)
    assert keys() == original_keys and call("get_app_state") == before
    call("set_timeline_flags", save_id=locked, lock=False)
    result = call("retarget_pose", source_save_id=source, target_save_id=target)
    assert result["matched_count"] == len(names) and result["unmatched_count"] == 0, result
    assert capture(target) == pose and capture(source) == pose
    assert call("get_timeline", save_id=target)["values"]["POS_X"] == 30
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    assert capture(target) == pose and capture(source) == pose
print("native retarget rejects locked rig atomically and transfers exact authored pose without changing root placement", flush=True)
