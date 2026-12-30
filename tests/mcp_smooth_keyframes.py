import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="smooth keyframe native regression test for a disposable editor")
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
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    if error is None:
        return result
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-smooth-curves-") as tmp:
    call("project_action", action="new", name="smooth-curves", folder=tmp)
    track = call("create_object", type="cube", name="curve sample")["save_id"]
    for frame, x in ((0, 0), (10, 25), (20, 90)):
        call("add_keyframe", save_id=track, frame=frame, values={"POS_X": x, "TRANSITION": "linear"})
    call("set_keyframe_channel_curve", save_id=track, frame=0, channel="POS_X",
         ease_in=[0.2, 0.3], ease_out=[0.8, 0.1])
    call("set_playback", marker=7, playing=False)
    saved = call("project_action", action="save")
    source = Path(saved["path"]).read_bytes()
    def keys():
        return [{k: v for k, v in item.items() if k != "selected"}
                for item in call("get_timeline", save_id=track)["keyframes"]]
    original = keys()
    initial = call("get_app_state")
    print("native smooth keyframe authored values and independent curves verified", flush=True)
    for invalid in ("invalid-transition", 42, None):
        response = call("smooth_keyframes", save_id=track, start_frame=0, end_frame=10,
                        transition=invalid, error=None)
        untouched = keys() == original
        if not response.get("isError", False) or not untouched:
            print("native smooth baseline observed", repr(invalid), "is_error",
                  response.get("isError", False), "authored_unchanged", untouched, flush=True)
        assert response.get("isError", False) and untouched, "native smooth invalid transition not rejected without mutation"
        assert keys() == original and call("get_app_state") == initial
        assert Path(saved["path"]).read_bytes() == source
    result = call("smooth_keyframes", save_id=track, start_frame=0, end_frame=10,
                  transition="EASEINOUTCUBIC")
    assert result["updated"] == 2 and result["frames"] == [0, 10]
    expected = json.loads(json.dumps(original))
    for row in expected[:2]:
        row["curve"]["transition"] = "easeinoutcubic"
        row["values"]["TRANSITION"] = "easeinoutcubic"
    assert keys() == expected, (keys(), expected)
    call("history_action", action="undo")
    assert keys()[1] == original[1] and keys()[0] == expected[0]
    call("history_action", action="undo")
    assert keys() == original
    call("history_action", action="redo")
    call("history_action", action="redo")
    assert keys() == expected
    saved = call("project_action", action="save")
    authored = [{k:v for k,v in row.items() if k != "id"} for row in expected]
    call("project_action", action="open", path=saved["path"])
    assert [{k:v for k,v in row.items() if k != "id"} for row in keys()] == authored
print("native smooth keyframes reject invalid transitions atomically and preserve existing keys, independent curves and history", flush=True)
