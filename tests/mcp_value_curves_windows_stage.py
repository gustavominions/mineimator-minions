import argparse
import json
from pathlib import Path
import tempfile
import re
import ctypes
from ctypes import wintypes
from PIL import ImageGrab
import time
import urllib.request


parser = argparse.ArgumentParser(description="keyframe curve regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--editor-pid", required=True, type=int)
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


user32 = ctypes.WinDLL("user32", use_last_error=True)
user32.SetProcessDpiAwarenessContext.argtypes = [ctypes.c_void_p]
user32.SetProcessDpiAwarenessContext.restype = wintypes.BOOL
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
user32.GetForegroundWindow.restype = wintypes.HWND
user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
user32.SetForegroundWindow.argtypes = [wintypes.HWND]
user32.GetDpiForWindow.argtypes = [wintypes.HWND]
user32.GetDpiForWindow.restype = wintypes.UINT
class MouseInput(ctypes.Structure):
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD), ("flags", wintypes.DWORD), ("time", wintypes.DWORD), ("extra", ctypes.c_size_t)]


class InputUnion(ctypes.Union):
    _fields_ = [("mouse", MouseInput)]


class Input(ctypes.Structure):
    _fields_ = [("type", wintypes.DWORD), ("data", InputUnion)]


user32.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(Input), ctypes.c_int]
user32.SendInput.restype = wintypes.UINT
user32.GetCursorPos.argtypes = [ctypes.POINTER(wintypes.POINT)]
user32.WindowFromPoint.argtypes = [wintypes.POINT]
user32.WindowFromPoint.restype = wintypes.HWND
user32.GetAncestor.argtypes = [wintypes.HWND, wintypes.UINT]
user32.GetAncestor.restype = wintypes.HWND
user32.GetSystemMetrics.argtypes = [ctypes.c_int]
user32.GetSystemMetrics.restype = ctypes.c_int


def send_mouse(flags, dx=0, dy=0, data=0):
    event = Input(0, InputUnion(MouseInput(dx, dy, data, flags, 0, 0)))
    ctypes.set_last_error(0)
    assert user32.SendInput(1, ctypes.byref(event), ctypes.sizeof(event)) == 1, ("native SendInput rejected", ctypes.get_last_error(), ctypes.sizeof(event))
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]


def owned_window(window):
    hwnd = int(window)
    pid = wintypes.DWORD()
    assert user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid)) and pid.value == opts.editor_pid, (hwnd, pid.value)
    assert user32.GetDpiForWindow(hwnd) == 96, "fixture requires native 1x desktop DPI"
    return hwnd


def focus(window):
    hwnd = owned_window(window)
    user32.SetForegroundWindow(hwnd)
    wait_for(lambda: user32.GetForegroundWindow() == hwnd, label="foreground disposable editor window")


def client_bounds(window):
    hwnd = owned_window(window)
    assert user32.GetForegroundWindow() == hwnd, "editor lost foreground desktop"
    bounds = wintypes.RECT()
    origin = wintypes.POINT(0, 0)
    assert user32.GetClientRect(hwnd, ctypes.byref(bounds))
    assert user32.ClientToScreen(hwnd, ctypes.byref(origin))
    width, height = bounds.right-bounds.left, bounds.bottom-bounds.top
    return origin.x, origin.y, width, height


def button(down):
    send_mouse(2 if down else 4)


def wheel(direction, steps=3):
    for _ in range(steps):
        send_mouse(0x0800, data=ctypes.c_uint(-120 if direction == "5" else 120).value)
        time.sleep(.1)


def capture(path, handle):
    window, x, y, _, _, red, green, blue, top, bottom = handle
    assert float(top)+12 <= float(y) <= float(bottom)-12, handle
    xx, yy = round(float(x)), round(float(y))
    rgb = tuple(map(int, (red, green, blue)))
    def presented():
        ox, oy, width, height = client_bounds(window)
        assert width >= 640 and height >= 480 and 7 <= xx < width-7 and 7 <= yy < height-7, (xx, yy, width, height)
        img = ImageGrab.grab(bbox=(ox, oy, ox+width, oy+height), all_screens=True).convert("RGB")
        assert img.size == (width, height)
        pixels = img.crop((xx-6, yy-6, xx+7, yy+7)).getdata()
        matches = sum(all(abs(a-b) <= 8 for a,b in zip(pixel,rgb)) for pixel in pixels)
        if matches >= 4:
            img.save(path)
            return True
        return False
    wait_for(presented, label="actual foreground D3D client screenshot with visible native handle")

def mouse(window, x, y):
    ox, oy, width, height = client_bounds(window)
    x, y = round(float(x)), round(float(y))
    assert 0 <= x < width and 0 <= y < height, (x, y, width, height)
    tx, ty = ox+x, oy+y
    vx, vy, vw, vh = (user32.GetSystemMetrics(i) for i in (76,77,78,79))
    assert vw > 1 and vh > 1 and vx <= tx < vx+vw and vy <= ty < vy+vh, (tx, ty, vx, vy, vw, vh)
    send_mouse(0x0001 | 0x4000 | 0x8000, round((tx-vx)*65535/(vw-1)), round((ty-vy)*65535/(vh-1)))
    point = wintypes.POINT()
    def at_target():
        assert user32.GetCursorPos(ctypes.byref(point))
        return abs(point.x-tx) <= 1 and abs(point.y-ty) <= 1
    wait_for(at_target, timeout=2, label="physical cursor at editor target")
    actual = user32.WindowFromPoint(point)
    root = user32.GetAncestor(actual, 2) if actual else None
    print("native input", "window", window, "client", (ox,oy,width,height), "cursor", (point.x,point.y), "hit", actual, "root", root, flush=True)
    assert root == int(window), ("physical cursor is not over disposable editor", actual, root, window)


def visible(pattern, offset, *, point=False):
    data = event(pattern, offset, stable=True)
    focus(data[0])
    for _ in range(8):
        y, top, bottom = map(float, (data[2], data[-2], data[-1]))
        if top + 20 <= y <= bottom - 20:
            return data
        mouse(data[0], data[1], (top + bottom) / 2)
        offset = opts.trace.stat().st_size
        direction = "5" if y > bottom - 20 else "4"
        wheel(direction, steps=2 if abs(y-(top+bottom)/2) > 120 else 1)
        data = event(pattern, offset, stable=True, accept=lambda h: abs(float(h[2])-y) > 2)
    raise AssertionError(("control remains clipped", data))


def control(number):
    regex = rf"VALUE_CONTROL id={number} wid=(\d+) x=([0-9.]+) y=([0-9.]+) top=([0-9.]+) bottom=([0-9.]+)"
    data = visible(regex, opts.trace.stat().st_size)
    window, x, y, *_ = data
    focus(window)
    mouse(window, x, y)
    offset = opts.trace.stat().st_size
    button(True)
    try:
        event(r"(VALUE_EXPANDED 1)" if number == 3 else rf"(VALUE_GROUP_PICK {number})", offset)
    finally:
        button(False)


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
