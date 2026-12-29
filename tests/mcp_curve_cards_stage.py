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


def wait_for(predicate, timeout=30, label="visible curve workspace"):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        answer = predicate()
        if answer:
            return answer
        time.sleep(.1)
    raise AssertionError(f"timed out waiting for {label}")


def event(pattern, offset=0, *, stable=False, accept=lambda _: True):
    def read():
        with opts.trace.open("rb") as stream:
            stream.seek(offset)
            found = re.findall(pattern, stream.read().decode(errors="replace"), re.DOTALL)
        if stable:
            return found[-1] if len(found) >= 2 and found[-1] == found[-2] and accept(found[-1]) else None
        return found[-1] if found and accept(found[-1]) else None
    return wait_for(read, label=pattern)


def capture(path, handle):
    request = path.with_suffix(".request")
    request.touch(exist_ok=False)
    wait_for(lambda: path.exists() and path.stat().st_size > 0 and not request.exists(), label="native GL widget presentation screenshot")
    assert not request.exists(), request
    size = subprocess.check_output(["identify", "-format", "%w %h %k", str(path)], timeout=10, text=True).split()
    assert len(size) == 3 and int(size[0]) >= 640 and int(size[1]) >= 480 and int(size[2]) > 10, size
    _, x, y, _, _, red, green, blue, top, bottom = handle
    assert float(top)+12 <= float(y) <= float(bottom)-12, handle
    xx, yy = round(float(x)), round(float(y))
    assert 7 <= xx < int(size[0])-7 and 7 <= yy < int(size[1])-7, (xx, yy, size)
    raw = subprocess.check_output(["convert", str(path), "-crop", f"13x13+{xx-6}+{yy-6}",
        "+repage", "-depth", "8", "rgb:-"], timeout=10)
    rgb = tuple(map(int, (red, green, blue)))
    matches = sum(all(abs(a-b) <= 8 for a,b in zip(raw[i:i+3], rgb))
                  for i in range(0, len(raw), 3))
    assert len(raw) == 13*13*3 and matches >= 4, ("native handle not visible in current frame", rgb, matches, path)


HANDLE = r"CURVE_HANDLE frame=10 wid=(\d+) x=([0-9.]+) y=([0-9.]+) w=([0-9.]+) h=([0-9.]+) rgb=(\d+),(\d+),(\d+) top=([0-9.]+) bottom=([0-9.]+)"

def settled_drag(offset):
    def read():
        with opts.trace.open("rb") as stream:
            stream.seek(offset)
            lines = stream.read().decode(errors="replace").splitlines()
        update = None
        settled = None
        for line in lines:
            match = re.fullmatch(r"CURVE_UPDATE frame=10 x=([0-9.]+) y=([0-9.]+)", line)
            if match:
                update = match.groups()
                settled = None
            elif line == "CURVE_STILL frame=10" and update:
                settled = update
        if settled and 42 <= float(settled[0]) <= 48 and 27 <= float(settled[1]) <= 33:
            return settled
        return None
    return wait_for(read, label="native moved and stationary handle")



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
    window, x, y = event(r"CURVE_CARD frame=10 wid=(\d+) x=([0-9.]+) y=([0-9.]+)", offset, stable=True)
    subprocess.run(["xdotool", "windowfocus", "--sync", window], check=True, timeout=5)
    offset = opts.trace.stat().st_size
    mouse(window, x, y)
    event(r"(CURVE_CARD_HOVER frame=10)", offset)
    offset = opts.trace.stat().st_size
    subprocess.run(["xdotool", "mousedown", "1"], check=True, timeout=5)
    try:
        event(r"(CURVE_PICK frame=10)", offset)
    finally:
        subprocess.run(["xdotool", "mouseup", "1"], check=True, timeout=5)
    wait_for(lambda: call("get_app_state")["timeline_marker"] == 10, label="native frame selection")
    actual = call("get_timeline", save_id=tl)
    assert [k["frame"] for k in actual["keyframes"] if k["selected"]] == [10], actual
    assert curves(tl) == before

    offset = opts.trace.stat().st_size
    handle = event(HANDLE, offset, stable=True)
    for _ in range(6):
        handle_y, top, bottom = map(float, (handle[2], handle[-2], handle[-1]))
        if top + 20 <= handle_y <= bottom - 20:
            break
        # The keyframe inspector scrolls independently of the timeline.
        mouse(handle[0], handle[1], (top + bottom) / 2)
        offset = opts.trace.stat().st_size
        direction = "5" if handle_y > bottom - 20 else "4"
        subprocess.run(["xdotool", "click", "--repeat", "3", "--delay", "100", direction], check=True, timeout=5)
        handle = event(HANDLE, offset, stable=True, accept=lambda h: abs(float(h[2])-handle_y) > 2)
    assert float(handle[-2])+20 <= float(handle[2]) <= float(handle[-1])-20, ("handle remains clipped", handle)
    handle_window, x, y, w, h, *_ = handle
    assert handle_window == window
    opts.screenshot.parent.mkdir(parents=True, exist_ok=True)
    capture(opts.screenshot, handle)
    offset = opts.trace.stat().st_size
    mouse(window, x, y)
    event(r"(CURVE_HOVER frame=10)", offset)
    offset = opts.trace.stat().st_size
    subprocess.run(["xdotool", "mousedown", "1"], check=True, timeout=5)
    try:
        event(r"(CURVE_BEGIN frame=10)", offset)
        offset = opts.trace.stat().st_size
        mouse(window, float(x) + float(w) * .2, float(y) - float(h) * .3)
        vx, vy = settled_drag(offset)
        assert 42 <= float(vx) <= 48 and 27 <= float(vy) <= 33, (vx, vy)
    finally:
        offset = opts.trace.stat().st_size
        subprocess.run(["xdotool", "mouseup", "1"], check=True, timeout=5)
    event(r"(CURVE_END frame=10)", offset)
    after = wait_for(lambda: c if (c := curves(tl)) != before else None, label="native handle mutation")
    assert after[10]["transition"] == "bezier"
    assert after[10]["ease_in"] == [float(vx)/100, float(vy)/100], after
    assert after[10]["ease_out"] == before[10]["ease_out"], after
    assert set(after) == set(before)
    assert all(after[k] == before[k] for k in before if k != 10)

    offset = opts.trace.stat().st_size
    moved_handle = event(HANDLE, offset, stable=True)
    assert moved_handle[0] == window and moved_handle[1:3] != handle[1:3], moved_handle
    edited = opts.screenshot.with_stem(opts.screenshot.stem + "-edited")
    capture(edited, moved_handle)
    assert edited.read_bytes() != opts.screenshot.read_bytes()
    call("history_action", action="undo")
    assert curves(tl) == before
    call("history_action", action="redo")
    assert curves(tl) == after
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    assert curves(tl) == after
print("native curve workspace selection, handle edit, undo/redo and persistence verified")
