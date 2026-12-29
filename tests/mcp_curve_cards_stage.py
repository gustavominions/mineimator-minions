import argparse
import json
from pathlib import Path
import tempfile
import re
import subprocess
import time
import urllib.request


parser = argparse.ArgumentParser(description="keyframe curve regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--screenshot", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=60) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result


def wait_for(predicate, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        answer = predicate()
        if answer:
            return answer
        time.sleep(.1)
    raise AssertionError("timed out waiting for visible curve workspace")


def event(pattern, offset=0):
    def read():
        with opts.trace.open("rb") as stream:
            stream.seek(offset)
            found = re.findall(pattern, stream.read().decode(errors="replace"))
        return found[-1] if found else None
    return wait_for(read)


def mouse(window, x, y, action=None):
    cmd = ["xdotool", "mousemove", "--window", window, str(round(float(x))), str(round(float(y)))]
    if action:
        cmd.extend(action)
    subprocess.run(cmd, check=True, timeout=5)


def curves(tl):
    return {k["frame"]: k["curve"] for k in call("get_timeline", save_id=tl)["keyframes"]}


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-curve-workspace-") as tmp:
    call("project_action", action="new", name="curve-workspace-test", folder=tmp)
    tl = call("create_object", type="cube", name="curve-target")["save_id"]
    for frame, x in ((0, 0), (10, 80), (20, 120), (30, 160)):
        call("add_keyframe", save_id=tl, frame=frame, values={"POS_X": x})
    call("set_keyframe_curve", save_id=tl, frame=0, transition="linear")
    call("set_keyframe_curve", save_id=tl, frame=10, ease_in=[.25, 0], ease_out=[.75, 0])
    call("set_keyframe_curve", save_id=tl, frame=20, transition="instant")
    call("select_timelines", save_ids=[tl])
    call("set_playback", marker=0, playing=False)

    before = curves(tl)
    offset = opts.trace.stat().st_size
    window, x, y = event(r"CURVE_CARD frame=10 wid=(\d+) x=([0-9.]+) y=([0-9.]+)", offset)
    subprocess.run(["xdotool", "windowfocus", "--sync", window], check=True, timeout=5)
    mouse(window, x, y)
    time.sleep(.35)
    offset = opts.trace.stat().st_size
    subprocess.run(["xdotool", "mousedown", "1"], check=True, timeout=5)
    try:
        time.sleep(.35)
    finally:
        subprocess.run(["xdotool", "mouseup", "1"], check=True, timeout=5)
    event(r"(CURVE_PICK frame=10)", offset)
    wait_for(lambda: call("get_app_state")["timeline_marker"] == 10)
    actual = call("get_timeline", save_id=tl)
    assert [k["frame"] for k in actual["keyframes"] if k["selected"]] == [10], actual
    assert curves(tl) == before

    handle_window, x, y, w, h = event(r"CURVE_HANDLE frame=10 wid=(\d+) x=([0-9.]+) y=([0-9.]+) w=([0-9.]+) h=([0-9.]+)", offset)
    assert handle_window == window
    opts.screenshot.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["import", "-window", window, str(opts.screenshot)], check=True, timeout=10)
    size = subprocess.check_output(["identify", "-format", "%w %h %k", str(opts.screenshot)], timeout=10, text=True).split()
    assert len(size) == 3 and int(size[0]) >= 640 and int(size[1]) >= 480 and int(size[2]) > 10, size
    mouse(window, x, y)
    time.sleep(.35)
    subprocess.run(["xdotool", "mousedown", "1"], check=True, timeout=5)
    try:
        time.sleep(.4)
        mouse(window, float(x) + float(w) * .2, float(y) - float(h) * .3)
        time.sleep(.8)
    finally:
        subprocess.run(["xdotool", "mouseup", "1"], check=True, timeout=5)
    after = wait_for(lambda: c if (c := curves(tl)) != before else None)
    assert after[10]["transition"] == "bezier" and after[10]["ease_in"] != before[10]["ease_in"]
    assert set(after) == set(before)
    assert all(after[k] == before[k] for k in before if k != 10)

    subprocess.run(["import", "-window", window, str(opts.screenshot.with_stem(opts.screenshot.stem + "-edited"))], check=True, timeout=10)
    call("history_action", action="undo")
    assert curves(tl) == before
    call("history_action", action="redo")
    assert curves(tl) == after
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    assert curves(tl) == after
print("native curve workspace selection, handle edit, undo/redo and persistence verified")
