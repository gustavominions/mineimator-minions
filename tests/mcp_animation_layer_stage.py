import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="batch keyframe regression test for a disposable editor")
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
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-animation-layer-") as tmp:
    call("project_action", action="new", name="layer-test", folder=tmp)
    call("set_playback", tempo=60, playing=False)
    target = call("create_object", type="cube", name="layer-target")["save_id"]
    control = call("create_object", type="cube", name="length-control")["save_id"]
    call("set_timeline_values", save_id=target, values={"POS_X": 1})
    call("set_playback", marker=0, playing=False)
    before = call("get_timeline", save_id=target)
    x = before["world_pos"][0]
    setup = call("test_animation_layer", save_id=target)
    assert setup["base_x"] == 1 and setup["x"] == x, setup
    assert call("get_app_state")["timeline_length"] == 24
    call("set_timeline_values", save_id=control, frame=50, values={"POS_X": 5})
    for marker, expected_delta in ((4,5), (14,7.5), (24,10), (25,0),
                                   (14,7.5), (14,7.5), (0,0), (24,10), (0,0)):
        call("set_playback", marker=marker, playing=False)
        now = call("get_timeline", save_id=target)
        assert abs(now["world_pos"][0] - (x + expected_delta)) < 1e-6, (marker, now)
        assert now["keyframes"] == before["keyframes"], (marker, now)
    call("set_playback", marker=14, playing=False)
    cleared = call("test_animation_layer", save_id=target, clear=True)
    assert cleared["base_x"] == 1 and cleared["x"] == x, cleared
    call("set_playback", marker=24, playing=False)
    assert call("get_timeline", save_id=target)["world_pos"][0] == x
print("native animation layer evaluation passed")
