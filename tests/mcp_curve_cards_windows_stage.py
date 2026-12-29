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

CARD = r"CURVE_CARD frame=10 wid=(\d+) x=([0-9.]+) y=([0-9.]+) w=([0-9.]+) h=([0-9.]+) top=([0-9.]+) bottom=([0-9.]+) outer=(\d+),(\d+),(\d+) inner=(\d+),(\d+),(\d+)"


def capture_card(card, path):
    window, cx, cy, cardw, cardh, top, bottom, *colors = card
    x, y, w, h = map(float, (cx, cy, cardw, cardh))
    assert float(top)+h/2+3 <= y <= float(bottom)-h/2-3, card
    outer, inner = tuple(map(int, colors[:3])), tuple(map(int, colors[3:]))
    assert outer != inner, (outer, inner)
    def presented():
        ox, oy, width, height = client_bounds(window)
        img = ImageGrab.grab(bbox=(ox,oy,ox+width,oy+height), all_screens=True).convert("RGB")
        assert img.size == (width,height)
        def matches(px, py, rgb, radius):
            xx, yy = round(px), round(py)
            assert radius <= xx < width-radius and radius <= yy < height-radius, (xx,yy,width,height)
            pixels = img.crop((xx-radius, yy-radius, xx+radius+1, yy+radius+1)).getdata()
            return sum(all(abs(a-b) <= 8 for a,b in zip(pixel,rgb)) for pixel in pixels)
        # Actual opaque outer margin and inner shaded graph-band colors.
        if matches(x-w/2+2, y+h/2-5, outer, 1) >= 2 and matches(x, y+7, inner, 2) >= 4:
            img.save(path)
            return True
        return False
    wait_for(presented, label="actual card colors in visible D3D client")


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
    card = event(CARD, offset, stable=True)
    window = card[0]
    focus(window)
    ox, oy, width, height = client_bounds(window)
    ImageGrab.grab(bbox=(ox, oy, ox+width, oy+height), all_screens=True).save(opts.screenshot.with_name("curve-before-scroll.png"))
    for _ in range(8):
        card_y, card_h, top, bottom = map(float, (card[2],card[4],card[5],card[6]))
        margin = card_h/2+3
        if top+margin <= card_y <= bottom-margin:
            break
        mouse(card[0], card[1], (top+bottom)/2)
        offset = opts.trace.stat().st_size
        direction = "5" if card_y > bottom-margin else "4"
        wheel(direction, steps=2 if abs(card_y-(top+bottom)/2) > 120 else 1)
        card = event(CARD, offset, stable=True, accept=lambda h: abs(float(h[2])-card_y)>2)
    capture_card(card, opts.screenshot.with_name("curve-pre-hover.png"))
    window, x, y, *_ = card
    offset = opts.trace.stat().st_size
    mouse(window, x, y)
    event(r"(CURVE_CARD_HOVER frame=10)", offset)
    offset = opts.trace.stat().st_size
    button(True)
    try:
        event(r"(CURVE_PICK frame=10)", offset)
    finally:
        button(False)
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
        wheel(direction)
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
    button(True)
    try:
        event(r"(CURVE_BEGIN frame=10)", offset)
        offset = opts.trace.stat().st_size
        mouse(window, float(x) + float(w) * .2, float(y) - float(h) * .3)
        vx, vy = settled_drag(offset)
        assert 42 <= float(vx) <= 48 and 27 <= float(vy) <= 33, (vx, vy)
    finally:
        offset = opts.trace.stat().st_size
        button(False)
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
