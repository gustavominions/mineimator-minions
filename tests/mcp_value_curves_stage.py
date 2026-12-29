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


def visible(pattern, offset, *, point=False):
    data = event(pattern, offset, stable=True)
    for _ in range(6):
        y, top, bottom = map(float, (data[2], data[-2], data[-1]))
        if top + 20 <= y <= bottom - 20:
            return data
        mouse(data[0], data[1], (top + bottom) / 2)
        offset = opts.trace.stat().st_size
        direction = "5" if y > bottom - 20 else "4"
        subprocess.run(["xdotool", "click", "--repeat", "3", "--delay", "100", direction], check=True, timeout=5)
        data = event(pattern, offset, stable=True, accept=lambda h: abs(float(h[2])-y) > 2)
    raise AssertionError(("control remains clipped", data))


def control(number):
    regex = rf"VALUE_CONTROL id={number} wid=(\d+) x=([0-9.]+) y=([0-9.]+) top=([0-9.]+) bottom=([0-9.]+)"
    data = visible(regex, opts.trace.stat().st_size)
    window, x, y, *_ = data
    subprocess.run(["xdotool", "windowfocus", "--sync", window], check=True, timeout=5)
    mouse(window, x, y)
    offset = opts.trace.stat().st_size
    subprocess.run(["xdotool", "mousedown", "1"], check=True, timeout=5)
    try:
        event(r"(VALUE_EXPANDED 1)" if number == 3 else rf"(VALUE_GROUP_PICK {number})", offset)
    finally:
        subprocess.run(["xdotool", "mouseup", "1"], check=True, timeout=5)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-value-curves-") as tmp:
    call("project_action", action="new", name="value-curves-test", folder=tmp)
    tl = call("create_object", type="cube", name="value-target")["save_id"]
    channels = ["POS_X","POS_Y","POS_Z","ROT_X","ROT_Y","ROT_Z","SCA_X","SCA_Y","SCA_Z"]
    poses = [
        [0,1,2, 0,10,20, 1,2,3],
        [80,100,120, 30,40,50, 2,3,4],
        [120,140,180, 90,100,110, 4,5,6],
        [160,200,300, 130,150,190, 7,8,9],
    ]
    for frame, pose in zip((0,10,20,30), poses):
        call("add_keyframe", save_id=tl, frame=frame, values=dict(zip(channels,pose)))
    call("set_keyframe_curve", save_id=tl, frame=10, ease_in=[.25,0], ease_out=[.75,0])
    call("set_keyframe_curve", save_id=tl, frame=20, transition="instant")
    call("select_timelines", save_ids=[tl])
    call("set_playback", marker=10, playing=False)
    original = call("get_timeline", save_id=tl)["keyframes"]
    changed = call("get_app_state")["project_changed"]
    control(3)
    for group in range(3):
        if group:
            control(group)
        pattern = rf"VALUE_POINT group={group} wid=(\d+) x=([0-9.]+) y=([0-9.]+) w=([0-9.]+) h=([0-9.]+) rgb=(\d+),(\d+),(\d+) top=([0-9.]+) bottom=([0-9.]+)"
        offset = opts.trace.stat().st_size
        point = visible(pattern, offset, point=True)
        values = event(rf"VALUE_MID group={group} x=([-+0-9.eE]+) y=([-+0-9.eE]+) z=([-+0-9.eE]+)", offset)
        screenshot = opts.screenshot.with_name(f"value-{group}.png")
        capture(screenshot, point)
        call("set_playback", marker=15, playing=False)
        live = call("get_timeline", save_id=tl)["values"]
        for axis, expected in enumerate(values):
            channel = channels[group*3+axis]
            actual = live[channel]
            assert abs(actual-float(expected)) < 1e-9, (channel, actual, expected)
            # Bézier control y values are both zero, so halfway progress is exactly 1/8.
            numeric = poses[1][group*3+axis] + (poses[2][group*3+axis]-poses[1][group*3+axis])*.125
            assert abs(actual-numeric) < 1e-9, (channel, actual, numeric)
        call("set_playback", marker=10, playing=False)
    assert call("get_timeline", save_id=tl)["keyframes"] == original
    assert call("get_app_state")["project_changed"] == changed
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    reopened = call("get_timeline", save_id=tl)["keyframes"]
    def authored(keys):
        for key in keys:
            assert set(key) == {"id", "frame", "selected", "values", "curve"}, key
        return [{name: key[name] for name in ("frame", "values", "curve")} for key in keys]
    assert authored(reopened) == authored(original), (authored(original), authored(reopened))
    assert not call("get_app_state")["project_changed"]
print("native position, rotation and scale visualization matches playback and leaves authored keyframes unchanged")
