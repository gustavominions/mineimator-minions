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
assert os.environ.get("MINEIMATOR_LIGHT_STOP_UI_QA") == "1"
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

    def current_window():
        return owned(user32.GetForegroundWindow())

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

    def current_window():
        return owned(int(command("getwindowfocus")))

    def capture(window, path):
        focus(window)
        x, y, w, h = bounds(window)
        image = ImageGrab.grab(bbox=(x, y, x + w, y + h), xdisplay=os.environ["DISPLAY"]).convert("RGB")
        assert image.size == (w, h) and len(set(image.getdata())) > 16
        image.save(path)
else:
    parser.error("physical light stop fixture requires Windows or Linux X11")

def panel(offset):
    try:
        return tuple(map(int, trace(r"STOP_UI_PANEL wid=(\d+) x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+)", offset)))
    except AssertionError:
        try:
            capture(current_window(), opts.screenshot.with_name("light-stop-panel-failure.png"))
        except (AssertionError, OSError, subprocess.SubprocessError) as exc:
            print(f"owned panel failure capture unavailable: {exc}", file=sys.stderr)
        raise

def control(name):
    last_y = None
    stalled = 0
    for _ in range(48):
        offset = opts.trace.stat().st_size
        window, px, py, pw, ph = panel(offset)
        assert pw > 50 and ph > 80
        wid, x, y, visible = map(int, trace(
            r"STOP_UI_CONTROL " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) visible=(\d+)", offset))
        assert wid == window
        owned(window)
        if visible:
            assert px <= x < px + pw and py <= y < py + ph
            return window, x, y
        stalled = stalled + 1 if y == last_y else 0
        last_y = y
        if stalled >= 5:
            break
        down = y >= py + ph // 2
        if sys.platform == "win32":
            click(window, px + pw - 6, py + ph - 10 if down else py + 10)
        else:
            scroll(window, px + pw // 2, py + ph // 2, down)
    capture(window, opts.screenshot.with_name("light-stop-scroll-failure.png"))
    raise AssertionError(f"could not scroll to native {name} light stop button")

def press(name, changed):
    window, x, y = control(name)
    offset = opts.trace.stat().st_size
    click(window, x, y)
    trace(r"(STOP_UI_ACTION " + re.escape(name) + r" changed=" + str(changed) + r")", offset)
    return window

def ready():
    return wait_for(lambda: (s if (s:=call("get_app_state"))["assets_ready"] and s["render_queue"]["editor_idle"] and not s["window_state"] and not s["placing"] else None),"native scene ready",180)

def render(camera, frame=0):
    state=ready()
    hashes={}
    for renderer in ("standard","realistic","quick"):
        result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer=renderer,
                    frame=frame,width=320,height=180,samples=2)
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png[:8]==bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II",png[16:24])==(320,180)
        hashes[renderer]=hashlib.sha256(png).hexdigest()
    assert call("get_app_state")==state
    return hashes

def timeline(sid):
    return call("get_timeline",save_id=sid)

def keyframes(sid):
    return {int(k["frame"]):{"values":k["values"],"curve":k["curve"],"channel_curves":k.get("channel_curves")}
            for k in timeline(sid)["keyframes"]}

def expect_strength(sid, old, frame, strength):
    expected=json.loads(json.dumps(old))
    expected[str(frame)]["values"]["LIGHT_STRENGTH"]=strength
    expected={int(k):v for k,v in expected.items()}
    actual=keyframes(sid)
    assert actual==expected,(expected,actual)
    return actual

def select_key(sid,frame):
    call("set_playback",marker=frame,playing=False)
    call("select_timelines",save_ids=[sid])
    offset=opts.trace.stat().st_size
    saved=call("project_action",action="save")
    assert saved["saved"]
    trace(r"(STOP_UI_SETUP frame="+str(frame)+r")",offset)
    return Path(saved["path"])

def set_strength(sid,frame,strength):
    result=call("set_light_output_keys",targets=[{"save_id":sid,"frame":frame,"strength":strength}])
    assert result["targets"][0]["strength"]==strength,result

def undo(action):
    assert call("history_action",action=action)["ok"]

ready()
with tempfile.TemporaryDirectory(prefix="minions-light-stop-") as tmp:
    call("project_action",action="new",name="light stop fixture",folder=tmp)
    camera=call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[110,-200,100],target=[0,0,14])
    angles=timeline(camera)["values"]
    call("set_timeline_values",save_id=camera,values={axis:round(angles.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False)
    call("create_object",type="cube",name="swatch",values={"POS_Z":8,"RGB_MUL":"#909090"})
    call("create_object",type="cube",name="floor",values={"POS_Z":-6,"SCA_X":8,"SCA_Y":8,"SCA_Z":.5,"RGB_MUL":"#909090"})
    point=call("create_object",type="point_light",name="point",values={"POS_Y":-64,"POS_Z":64,"LIGHT_RANGE":200,"LIGHT_STRENGTH":.75,
               "LIGHT_COLOR":"#FFDFBD","LIGHT_VOLUME_STRENGTH":.25,"LIGHT_SPECULAR_STRENGTH":.4})["save_id"]
    neighbor=call("create_object",type="point_light",name="neighbor",values={"POS_X":50,"POS_Y":-60,"POS_Z":48,"LIGHT_RANGE":160,
               "LIGHT_STRENGTH":.2,"LIGHT_COLOR":"#A0C0FF"})["save_id"]
    boundary=call("create_object",type="point_light",name="boundary",values={"LIGHT_STRENGTH":0})["save_id"]
    call("set_timeline_flags",save_id=boundary,hide=True)
    call("set_light_shadows",targets=[{"save_id":point,"shadows":False}])
    call("add_keyframe",save_id=point,frame=0,values={"LIGHT_STRENGTH":.75})
    call("add_keyframe",save_id=point,frame=10,values={"LIGHT_STRENGTH":1.25})
    call("add_keyframe",save_id=boundary,frame=0,values={"LIGHT_STRENGTH":0})
    path=select_key(point,0)
    original=keyframes(point)
    other=timeline(neighbor)
    boundary_keys=keyframes(boundary)
    assert original[0]["values"]["LIGHT_STRENGTH"]==.75 and original[10]["values"]["LIGHT_STRENGTH"]==1.25
    base=render(camera,0)
    untouched=render(camera,10)
    window=press("up",1)
    double=expect_strength(point,original,0,1.5)
    assert timeline(neighbor)==other and keyframes(boundary)==boundary_keys
    assert timeline(point)["casts_shadows"]==False
    doubled=render(camera,0)
    assert all(base[r]!=doubled[r] for r in ("standard","realistic")),(base,doubled)
    assert render(camera,10)==untouched
    capture(window,opts.screenshot)

    press("down",1)
    assert keyframes(point)==original and render(camera,0)==base
    undo("undo")
    assert keyframes(point)==double and render(camera,0)==doubled
    undo("undo")
    assert keyframes(point)==original and render(camera,0)==base
    undo("redo")
    assert keyframes(point)==double
    undo("redo")
    assert keyframes(point)==original
    set_strength(point,0,1.5)
    assert keyframes(point)==double and render(camera,0)==doubled
    set_strength(point,0,.75)
    press("down",1)
    half=expect_strength(point,original,0,.375)
    halved=render(camera,0)
    assert all(base[r]!=halved[r] for r in ("standard","realistic"))
    undo("undo")
    assert keyframes(point)==original
    set_strength(point,0,.375)
    assert keyframes(point)==half and render(camera,0)==halved
    assert timeline(neighbor)==other and keyframes(boundary)==boundary_keys

    select_key(boundary,0)
    clean=ready()
    press("up",0)
    press("down",0)
    assert ready()==clean and not clean["project_changed"] and keyframes(boundary)==boundary_keys
    set_strength(boundary,0,60000000)
    select_key(boundary,0)
    bounded=keyframes(boundary)
    clean=ready()
    press("up",0)
    assert ready()==clean and not clean["project_changed"] and keyframes(boundary)==bounded
    undo("undo")
    assert keyframes(boundary)==boundary_keys
    assert keyframes(point)==half and timeline(neighbor)==other
    assert render(camera,0)==halved and render(camera,10)==untouched

    path=select_key(point,0)
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready()
    assert keyframes(point)==half and keyframes(boundary)==boundary_keys
    assert keyframes(neighbor)=={int(k["frame"]):{"values":k["values"],"curve":k["curve"],"channel_curves":k.get("channel_curves")} for k in other["keyframes"]}
    assert render(camera,0)==halved and render(camera,10)==untouched
    print("LIGHT_STOP_PNG",json.dumps({"base":base,"double":doubled,"half":halved,"frame10":untouched},sort_keys=True),flush=True)
    print("native physical light intensity stops halve and double one authored key, exact direct MCP RGB-independent render, bounds and zero no-op, isolated native undo redo and reopen",flush=True)
