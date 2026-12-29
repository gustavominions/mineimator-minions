import argparse
import os
import subprocess
import json
from pathlib import Path
import re
import tempfile
import time
import urllib.request
from PIL import ImageGrab


parser = argparse.ArgumentParser(description="native animation layer panel regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--editor-pid", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--screenshot", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(name, /, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    request = urllib.request.Request(url, data, headers={
        "Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=20) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return json.loads(result["content"][0]["text"])


def wait_for(predicate, label, timeout=20):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(0.1)
    raise AssertionError(f"timed out: {label}")


def trace(pattern, offset=0, accept=lambda _: True):
    def read():
        with opts.trace.open("rb") as stream:
            stream.seek(offset)
            matches = re.findall(pattern, stream.read().decode(errors="replace"))
        return next((match for match in reversed(matches) if accept(match)), None)
    return wait_for(read, pattern)


def command(*args):
    return subprocess.check_output(["xdotool", *map(str, args)], text=True, timeout=5).strip()


def owned(window):
    hwnd = int(window)
    assert int(command("getwindowpid", hwnd)) == opts.editor_pid
    return hwnd


def focus(window):
    hwnd = owned(window)
    command("windowfocus", "--sync", hwnd)
    wait_for(lambda: int(command("getwindowfocus")) == hwnd, "focused disposable editor window")


def bounds(window):
    hwnd = owned(window)
    values = dict(line.split("=", 1) for line in command("getwindowgeometry", "--shell", hwnd).splitlines() if "=" in line)
    return tuple(int(values[key]) for key in ("X", "Y", "WIDTH", "HEIGHT"))


def move(window, x, y, *, client=False):
    hwnd = owned(window)
    focus(hwnd)
    ox, oy, width, height = bounds(hwnd)
    x, y = int(x), int(y)
    if client:
        assert 0 <= x < width and 0 <= y < height, (x, y, width, height)
        command("mousemove", "--window", hwnd, x, y)
    else:
        assert ox <= x < ox + width and oy <= y < oy + height, (x, y, ox, oy, width, height)
        command("mousemove", x, y)
    time.sleep(0.15)
    assert int(command("getwindowfocus")) == hwnd


def click(window, x, y, *, client=False):
    move(window, x, y, client=client)
    command("mousedown", 1)
    try:
        time.sleep(0.12)
    finally:
        command("mouseup", 1)
    time.sleep(0.15)


def click_toolbar(window, x, y):
    offset = opts.trace.stat().st_size
    move(window, x, y, client=True)
    trace(r"(ANIM_LAYER_BUTTON_HOVER)", offset)
    offset = opts.trace.stat().st_size
    command("mousedown", 1)
    try:
        trace(r"(ANIM_LAYER_BUTTON_DOWN)", offset)
    finally:
        command("mouseup", 1)
    trace(r"(ANIM_LAYER_BUTTON_OPEN)", offset)


def control(window, name, enabled=1):
    match = trace(r"ANIM_LAYER_UI " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(\d+)",
                  accept=lambda item: int(item[0]) == int(window) and int(item[3]) == enabled)
    assert match[0] == str(window)
    return int(match[1]), int(match[2])


def click_control(window, name):
    x, y = control(window, name)
    click(window, x, y)


def set_text(window, name, value):
    x, y = control(window, name)
    click(window, x, y)
    assert int(command("getwindowfocus")) == owned(window)
    command("key", "--clearmodifiers", "ctrl+a")
    command("type", "--clearmodifiers", "--delay", 40, value)


def capture(window, path):
    focus(window)
    x, y, w, h = bounds(window)
    assert w >= 300 and h >= 200
    image = ImageGrab.grab(bbox=(x, y, x+w, y+h), xdisplay=os.environ["DISPLAY"]).convert("RGB")
    assert image.size == (w, h) and len(set(image.getdata())) > 16
    image.save(path)


def visible(window):
    result = subprocess.run(["xwininfo", "-id", str(window)], capture_output=True, text=True, timeout=5)
    return result.returncode == 0 and "Map State: IsViewable" in result.stdout


def wait_editor_idle():
    offset = opts.trace.stat().st_size
    trace(r"(ANIM_LAYER_ACTION_READY idle=1)", offset)


def tracks(target):
    for item in call("list_animation_layers")["tracks"]:
        if item["target"] == target:
            return item["layers"]
    return []


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-animation-layer-panel-") as tmp:
    call("project_action", action="new", name="layer-panel-test", folder=tmp)
    wait_editor_idle()
    call("set_playback", tempo=30, playing=False)
    source = call("create_object", type="cube", name="clip-source")["save_id"]
    target = call("create_object", type="cube", name="layer-target")["save_id"]
    wait_editor_idle()
    for frame, x in ((0, 11), (10, 21)):
        call("set_timeline_values", save_id=source, frame=frame, values={"POS_X": x, "TRANSITION": "linear"})
    wait_editor_idle()
    clip = call("create_animation_layer_clip", save_id=source, name="walk", start_frame=0, end_frame=10)["clip_id"]
    call("set_timeline_values", save_id=target, values={"POS_X": 1})
    call("select_timelines", save_ids=[target])
    call("set_playback", tempo=60, marker=4, playing=False)
    wait_editor_idle()
    base = call("get_timeline", save_id=target)["world_pos"][0]
    offset = opts.trace.stat().st_size
    main, x, y = trace(r"ANIM_LAYER_BUTTON wid=(\d+) x=(\d+) y=(\d+)", offset)
    focus(main)
    click_toolbar(main, x, y)
    dialog, _, _, _ = trace(r"ANIM_LAYER_UI add wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(1)", offset)
    assert dialog != main
    focus(dialog)
    call("select_timelines", save_ids=[source])
    set_text(dialog, "start", "6")
    set_text(dialog, "speed", "2")
    set_text(dialog, "weight", "0.5")
    click_control(dialog, "add")
    layer = wait_for(lambda: tracks(target) or None, "real Add layer widget")[0]
    assert not tracks(source), "dialog silently retargeted after native selection changed"
    assert layer["clip"] == clip and layer["start"] == 6 and layer["speed"] == 2 and layer["weight"] == 0.5 and layer["enabled"], layer
    call("set_playback", marker=11, playing=False)
    assert abs(call("get_timeline", save_id=target)["world_pos"][0] - (base + 7.5)) < 1e-6
    capture(dialog, opts.screenshot)

    offset = opts.trace.stat().st_size
    trace(r"(ANIM_LAYER_MUTE checked=0)", offset)
    offset = opts.trace.stat().st_size
    click_control(dialog, "mute")
    trace(r"(ANIM_LAYER_MUTE checked=1)", offset)
    offset = opts.trace.stat().st_size
    click_control(dialog, "update")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1 enabled=0)", offset)
    wait_for(lambda: tracks(target) and not tracks(target)[0]["enabled"], "real mute and update widgets")
    assert abs(call("get_timeline", save_id=target)["world_pos"][0] - base) < 1e-6
    capture(dialog, opts.screenshot.with_name(opts.screenshot.stem + "-muted.png"))

    click_control(dialog, "remove")
    wait_for(lambda: tracks(target) == [], "real Remove layer widget")
    call("history_action", action="undo")
    assert tracks(target) and not tracks(target)[0]["enabled"]
    call("history_action", action="undo")
    assert tracks(target) == [layer]
    assert abs(call("get_timeline", save_id=target)["world_pos"][0] - (base + 7.5)) < 1e-6
    control(dialog, "remove")
    path = call("project_action", action="save")["path"]
    call("project_action", action="open", path=path)
    wait_editor_idle()
    wait_for(lambda: not visible(dialog), "panel closed on project reset")
    assert tracks(target) == [layer]
    call("set_playback", marker=11, playing=False)
    assert abs(call("get_timeline", save_id=target)["world_pos"][0] - (base + 7.5)) < 1e-6
    call("project_action", action="new", name="layer-panel-finished", folder=tmp)
print("native animation layer panel physical controls, history, persistence and reset passed")
