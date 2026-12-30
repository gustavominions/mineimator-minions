import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request

from PIL import ImageGrab

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--editor-pid", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--screenshot", required=True, type=Path)
opts = parser.parse_args()
assert os.environ.get("MINEIMATOR_GRADE_UI_QA") == "1"
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return result if raw else json.loads(result["content"][0]["text"])

def wait_for(predicate, label, timeout=20):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(0.1)
    raise AssertionError(f"timed out: {label}")

def trace(pattern, offset):
    def read():
        with opts.trace.open("rb") as stream:
            stream.seek(offset)
            matches = re.findall(pattern, stream.read().decode(errors="replace"))
        return matches[-1] if matches else None
    return wait_for(read, pattern)

if sys.platform == "win32":
    import ctypes
    from ctypes import wintypes

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    user32.SetProcessDpiAwarenessContext.argtypes = [ctypes.c_void_p]
    user32.SetProcessDpiAwarenessContext.restype = wintypes.BOOL
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
    user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
    user32.SetForegroundWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.restype = wintypes.UINT
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.mouse_event.argtypes = [wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_size_t]
    user32.OpenClipboard.argtypes = [wintypes.HWND]
    user32.OpenClipboard.restype = wintypes.BOOL
    user32.EmptyClipboard.restype = wintypes.BOOL
    user32.GetClipboardData.argtypes = [wintypes.UINT]
    user32.GetClipboardData.restype = wintypes.HANDLE
    user32.SetClipboardData.argtypes = [wintypes.UINT, wintypes.HANDLE]
    user32.SetClipboardData.restype = wintypes.HANDLE
    user32.CloseClipboard.restype = wintypes.BOOL
    kernel32.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
    kernel32.GlobalAlloc.restype = wintypes.HGLOBAL
    kernel32.GlobalLock.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalLock.restype = ctypes.c_void_p
    kernel32.GlobalUnlock.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalFree.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalFree.restype = wintypes.HGLOBAL
    kernel32.GlobalSize.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalSize.restype = ctypes.c_size_t
    kernel32.GetModuleHandleW.argtypes = [wintypes.LPCWSTR]
    kernel32.GetModuleHandleW.restype = wintypes.HMODULE
    user32.CreateWindowExW.argtypes = [wintypes.DWORD, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.DWORD,
                                     ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                     wintypes.HWND, wintypes.HMENU, wintypes.HINSTANCE, ctypes.c_void_p]
    user32.CreateWindowExW.restype = wintypes.HWND
    user32.DestroyWindow.argtypes = [wintypes.HWND]
    user32.DestroyWindow.restype = wintypes.BOOL

    def owned(window):
        hwnd = int(window)
        pid = wintypes.DWORD()
        assert user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid)) and pid.value == opts.editor_pid
        assert user32.GetDpiForWindow(hwnd) == 96
        return hwnd

    def focus(window):
        hwnd = owned(window)
        user32.SetForegroundWindow(hwnd)
        wait_for(lambda: user32.GetForegroundWindow() == hwnd, "foreground editor window")

    def bounds(window):
        hwnd = owned(window)
        rect = wintypes.RECT()
        origin = wintypes.POINT()
        assert user32.GetClientRect(hwnd, ctypes.byref(rect))
        assert user32.ClientToScreen(hwnd, ctypes.byref(origin))
        return origin.x, origin.y, rect.right - rect.left, rect.bottom - rect.top

    def move(window, x, y):
        hwnd = owned(window)
        focus(hwnd)
        ox, oy, width, height = bounds(hwnd)
        assert 0 <= x < width and 0 <= y < height, (x, y, width, height)
        assert user32.SetCursorPos(ox + x, oy + y)
        time.sleep(0.15)
        assert user32.GetForegroundWindow() == hwnd

    def click(window, x, y):
        move(window, x, y)
        user32.mouse_event(2, 0, 0, 0, 0)
        try:
            time.sleep(0.15)
        finally:
            user32.mouse_event(4, 0, 0, 0, 0)

    def scroll(window, x, y, down):
        move(window, x, y)
        for _ in range(3):
            user32.mouse_event(0x800, 0, 0, ctypes.c_uint(-120 if down else 120).value, 0)
            time.sleep(0.08)

    def clipboard_read():
        wait_for(lambda: bool(user32.OpenClipboard(None)), "open clipboard")
        try:
            handle = user32.GetClipboardData(13)
            assert handle
            size = kernel32.GlobalSize(handle)
            assert 2 <= size <= 16384
            ptr = kernel32.GlobalLock(handle)
            assert ptr
            try:
                raw = ctypes.string_at(ptr, size)
                end = next(i for i in range(0, len(raw) - 1, 2) if raw[i:i + 2] == b"\0\0")
                return raw[:end].decode("utf-16-le")
            finally:
                kernel32.GlobalUnlock(handle)
        finally:
            assert user32.CloseClipboard()

    def clipboard_write(text):
        data = (text + "\0").encode("utf-16-le")
        handle = kernel32.GlobalAlloc(2, len(data))
        assert handle
        try:
            ptr = kernel32.GlobalLock(handle)
            assert ptr
            ctypes.memmove(ptr, data, len(data))
            kernel32.GlobalUnlock(handle)
            hwnd = user32.CreateWindowExW(0, "STATIC", "grade clipboard fixture", 0, 0, 0, 0, 0,
                                           None, None, kernel32.GetModuleHandleW(None), None)
            assert hwnd
            try:
                wait_for(lambda: bool(user32.OpenClipboard(hwnd)), "open clipboard")
                try:
                    assert user32.EmptyClipboard()
                    assert user32.SetClipboardData(13, handle)
                    handle = None
                finally:
                    assert user32.CloseClipboard()
            finally:
                assert user32.DestroyWindow(hwnd)
        finally:
            if handle:
                kernel32.GlobalFree(handle)

    def capture(window, path):
        focus(window)
        x, y, w, h = bounds(window)
        image = ImageGrab.grab(bbox=(x, y, x + w, y + h), all_screens=True).convert("RGB")
        assert image.size == (w, h) and len(set(image.getdata())) > 16
        image.save(path)

elif sys.platform == "linux":
    assert os.environ.get("DISPLAY") and os.environ.get("XAUTHORITY")
    def command(*args):
        return subprocess.check_output(["xdotool", *map(str, args)], text=True, timeout=5).strip()

    def owned(window):
        hwnd = int(window)
        assert int(command("getwindowpid", hwnd)) == opts.editor_pid
        return hwnd

    def focus(window):
        hwnd = owned(window)
        command("windowfocus", "--sync", hwnd)
        wait_for(lambda: int(command("getwindowfocus")) == hwnd, "focused editor window")

    def bounds(window):
        hwnd = owned(window)
        values = dict(line.split("=", 1) for line in command("getwindowgeometry", "--shell", hwnd).splitlines() if "=" in line)
        return tuple(int(values[key]) for key in ("X", "Y", "WIDTH", "HEIGHT"))

    def move(window, x, y):
        hwnd = owned(window)
        focus(hwnd)
        _, _, width, height = bounds(hwnd)
        assert 0 <= x < width and 0 <= y < height, (x, y, width, height)
        command("mousemove", "--window", hwnd, x, y)
        time.sleep(0.15)
        assert int(command("getwindowfocus")) == hwnd

    def click(window, x, y):
        move(window, x, y)
        command("mousedown", 1)
        try:
            time.sleep(0.15)
        finally:
            command("mouseup", 1)

    def scroll(window, x, y, down):
        move(window, x, y)
        command("click", "--repeat", 3, "--delay", 80, 5 if down else 4)

    def clipboard_read():
        return subprocess.check_output(["xclip", "-selection", "clipboard", "-o"], timeout=5).decode("utf-8")

    def clipboard_write(text):
        subprocess.run(["xclip", "-selection", "clipboard", "-i"], input=text.encode("utf-8"),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=5)

    def capture(window, path):
        focus(window)
        x, y, w, h = bounds(window)
        image = ImageGrab.grab(bbox=(x, y, x + w, y + h), xdisplay=os.environ["DISPLAY"]).convert("RGB")
        assert image.size == (w, h) and len(set(image.getdata())) > 16
        image.save(path)
else:
    parser.error("physical grade fixture requires Windows or Linux X11")

def panel(offset):
    return tuple(map(int, trace(r"GRADE_UI_PANEL wid=(\d+) x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+)", offset)))

def control(name):
    for _ in range(48):
        offset = opts.trace.stat().st_size
        window, px, py, pw, ph = panel(offset)
        assert pw > 50 and ph > 80
        wid, x, y, visible = map(int, trace(
            r"GRADE_UI_CONTROL " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) visible=(\d+)", offset))
        assert wid == window
        owned(window)
        if visible:
            assert px <= x < px + pw and py <= y < py + ph
            return window, x, y
        down = y >= py + ph // 2
        if sys.platform == "win32":
            # The D3D panel is narrow, and wheel focus may be claimed by a child
            # control. Click the native vertical scrollbar page track instead.
            track_x = px + pw - 6
            track_y = py + ph - 10 if down else py + 10
            click(window, track_x, track_y)
            print("GRADE_UI_TRACK", name, track_x, track_y, y, flush=True)
        else:
            scroll(window, px + pw // 2, py + ph // 2, down)
        time.sleep(0.35)
    capture(window, opts.screenshot.with_name("grade-preset-scroll-failure.png"))
    raise AssertionError(f"could not scroll to native {name} button")

def press(name, outcome, changed):
    window, x, y = control(name)
    offset = opts.trace.stat().st_size
    click(window, x, y)
    trace(r"(GRADE_UI_ACTION " + re.escape(outcome) + r" changed=" + str(changed) + r")", offset)
    return window

def grade():
    return call("get_grade_preset")

def technical():
    values = call("get_color_grading")
    return {key: values[key] for key in ("tonemapper", "exposure", "gamma")}

def render(camera):
    hashes = {}
    for renderer in ("standard", "realistic", "quick"):
        result = call("render_camera_frame", raw=True, renderer=renderer, camera_save_id=camera,
                      frame=0, width=320, height=180, samples=2)
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II", png[16:24]) == (320, 180)
        hashes[renderer] = hashlib.sha256(png).hexdigest()
    return hashes

neutral = {"format": "mineimator-grade", "version": 1, "warmth": 0, "lift": 0,
           "grade_gamma": 1, "gain": 1, "contrast": 1, "contrast_pivot": 0.5,
           "lift_color": "#FFFFFF", "grade_gamma_color": "#FFFFFF", "gain_color": "#FFFFFF"}
graded = dict(neutral, warmth=0.6, lift=0.15, grade_gamma=1.4, gain=0.8, contrast=1.5,
              contrast_pivot=0.25, lift_color="#D08040", grade_gamma_color="#4080D0", gain_color="#80D040")
assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-grade-ui-") as tmp:
    call("project_action", action="new", name="grade ui fixture", folder=tmp)
    camera = call("create_object", type="camera", name="grade camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="gray", values={"POS_Z": 8, "RGB_MUL": "#808080"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45,
         sky_color="#7090A0", twilight=False, brightness=1)
    call("set_color_grading", tonemapper="aces", exposure=1.3, gamma=2.1)
    effect = call("add_camera_effect", camera_save_id=camera, effect="color_correction")["effect_save_id"]
    call("set_timeline_values", save_id=effect, values={"CAM_FX_SATURATION": 0.6, "CAM_FX_CONTRAST": 0.2})
    call("set_playback", marker=0, playing=False)
    assert grade() == neutral
    tech, cam = technical(), call("get_timeline", save_id=effect)["values"]
    base = render(camera)
    assert call("apply_grade_preset", preset=graded) == {"changed": True, "preset": graded}
    expected = render(camera)
    assert expected["quick"] == base["quick"] and all(expected[r] != base[r] for r in ("standard", "realistic"))
    saved = call("project_action", action="save")
    assert saved["saved"] and not call("get_app_state")["project_changed"]
    def check(preset, image, dirty=None):
        assert grade() == preset and technical() == tech
        assert call("get_timeline", save_id=effect)["values"] == cam
        assert render(camera) == image
        if dirty is not None:
            assert call("get_app_state")["project_changed"] == dirty

    window = press("copy", "copy", 0)
    exported = json.loads(clipboard_read())
    assert exported == graded
    check(graded, expected, False)
    capture(window, opts.screenshot)
    assert call("history_action", action="undo")["ok"]
    check(neutral, base)
    assert call("history_action", action="redo")["ok"]
    check(graded, expected)
    assert call("project_action", action="save")["saved"]
    check(graded, expected, False)
    assert json.loads(clipboard_read()) == graded

    press("reset", "reset", 1)
    check(neutral, base, True)
    assert json.loads(clipboard_read()) == graded
    press("paste", "paste", 1)
    check(graded, expected, True)
    assert call("history_action", action="undo")["ok"]
    check(neutral, base)
    assert call("history_action", action="redo")["ok"]
    check(graded, expected)

    assert call("project_action", action="save")["saved"]
    check(graded, expected, False)
    press("paste", "paste", 0)
    check(graded, expected, False)
    for invalid in ('{"format":"mineimator-grade","version":1,"exposure":99}', 'not a grade'):
        clipboard_write(invalid)
        press("paste", "rejected", 0)
        check(graded, expected, False)
    assert call("history_action", action="undo")["ok"]
    check(neutral, base)
    assert call("history_action", action="redo")["ok"]
    check(graded, expected)

    press("reset", "reset", 1)
    check(neutral, base, True)
    assert call("project_action", action="save")["saved"]
    press("reset", "reset", 0)
    check(neutral, base, False)
    assert call("history_action", action="undo")["ok"]
    check(graded, expected)
    assert call("project_action", action="save")["saved"]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    check(graded, expected, False)

print("native physical grade copy/paste/reset, actual clipboard, invalid/no-op, one undo, render parity and persistence passed")
