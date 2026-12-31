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
assert os.environ.get("MINEIMATOR_SUNLIGHT_UI_QA") == "1"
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
    parser.error("physical sunlight fixture requires Windows or Linux X11")

def panel(offset):
    try:
        return tuple(map(int, trace(r"SUNLIGHT_UI_PANEL wid=(\d+) x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+)", offset)))
    except AssertionError:
        try:
            capture(current_window(), opts.screenshot.with_name("sunlight-panel-failure.png"))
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
            r"SUNLIGHT_UI_CONTROL " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) visible=(\d+)", offset))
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
    capture(window, opts.screenshot.with_name("sunlight-scroll-failure.png"))
    raise AssertionError(f"could not scroll to native {name} sunlight button")

def press(name, changed):
    window, x, y = control(name)
    offset = opts.trace.stat().st_size
    click(window, x, y)
    trace(r"(SUNLIGHT_UI_ACTION " + re.escape(name) + r" changed=" + str(changed) + r")", offset)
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

def environment():
    return call("get_environment")

def bgr(color):
    assert color.startswith("#") and len(color)==7
    r,g,b=(int(color[i:i+2],16) for i in (1,3,5))
    return r | (g<<8) | (b<<16)

def check_env(before,color):
    expected=dict(before,sunlight_color=color)
    assert wait_for(lambda: environment()==expected,("sunlight color",expected))
    assert environment()==expected

def keyframes(sid):
    return {int(k["frame"]):{"values":k["values"],"curve":k["curve"],"channel_curves":k.get("channel_curves")}
            for k in call("get_timeline",save_id=sid)["keyframes"]}

ready()
with tempfile.TemporaryDirectory(prefix="minions-sunlight-temperature-") as tmp:
    call("project_action",action="new",name="sunlight temperature fixture",folder=tmp)
    camera=call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[110,-200,100],target=[0,0,14])
    angles=call("get_timeline",save_id=camera)["values"]
    call("set_timeline_values",save_id=camera,values={axis:round(angles.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
    cube=call("create_object",type="cube",name="swatch",values={"POS_Z":8,"RGB_MUL":"#808080"})["save_id"]
    call("create_object",type="cube",name="floor",values={"POS_Z":-6,"SCA_X":8,"SCA_Y":8,"SCA_Z":.5,"RGB_MUL":"#909090"})
    calibrator=call("create_object",type="point_light",name="hidden conversion reference")["save_id"]
    call("set_timeline_flags",save_id=calibrator,hide=True)
    colors={}
    for kelvin in (2700,3200,5600,6500,8000):
        result=call("set_light_temperature",save_id=calibrator,kelvin=kelvin)
        assert result["kelvin"]==kelvin and result["save_id"]==calibrator
        colors[kelvin]=result["color"]
    assert colors[6500]=="#FFFFFF" and len(set(colors.values()))==5
    warm,cool,white,day=colors[3200],colors[8000],colors[6500],colors[5600]
    assert call("get_timeline",save_id=calibrator)["hide"]
    call("set_environment",sky_time=45,sky_rotation=0,twilight=False,sky_clouds_show=False,
         ground_show=False,fog_show=False,sunlight_strength=1,sunlight_color=white,ambient_color="#101010",brightness=1)
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[cube])
    setup_offset=opts.trace.stat().st_size
    saved=call("project_action",action="save")
    assert saved["saved"]
    trace(r"(SUNLIGHT_UI_SETUP sky=1)",setup_offset)
    path=Path(saved["path"])
    base_env=environment()
    assert base_env["sunlight_color"]==white
    base=render(camera)

    window=press("3200",1)
    check_env(base_env,warm)
    warm_image=render(camera)
    assert all(warm_image[r]!=base[r] for r in ("standard","realistic")),(warm_image,base)
    capture(window,opts.screenshot)
    assert call("project_action",action="save")["saved"]
    press("3200",0)
    check_env(base_env,warm)
    assert not call("get_app_state")["project_changed"] and render(camera)==warm_image
    assert call("history_action",action="undo")["ok"]
    check_env(base_env,white)
    assert render(camera)==base
    assert call("history_action",action="redo")["ok"]
    check_env(base_env,warm)
    assert render(camera)==warm_image
    assert call("project_action",action="save")["saved"]
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready()
    check_env(base_env,warm)
    assert render(camera)==warm_image
    call("set_environment",sunlight_color=white)
    check_env(base_env,white)
    assert render(camera)==base
    call("set_environment",sunlight_color=warm)
    check_env(base_env,warm)
    assert render(camera)==warm_image
    print("SUNLIGHT_BASE_KELVIN",warm,colors,base,warm_image,flush=True)
    call("set_environment",sunlight_color=white)

    env=call("create_object",type="environment",name="animated sunlight")["save_id"]
    call("set_timeline_values",save_id=env,frame=0,values={"ENV_SUNLIGHT_COLOR":warm})
    call("add_keyframe",save_id=env,frame=10,values={"ENV_SUNLIGHT_COLOR":day})
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[env])
    assert call("project_action",action="save")["saved"]
    before_keys=keyframes(env)
    assert set(before_keys)=={0,10},before_keys
    assert before_keys[0]["values"]["ENV_SUNLIGHT_COLOR"]==bgr(warm),before_keys
    assert before_keys[10]["values"]["ENV_SUNLIGHT_COLOR"]==bgr(day),before_keys
    timeline_env=environment()
    assert timeline_env["sunlight_color"]==warm
    first_img=render(camera,0)
    second_img=render(camera,10)
    window=press("8000",1)
    check_env(timeline_env,cool)
    expected_keys=json.loads(json.dumps(before_keys))
    expected_keys={int(k):v for k,v in expected_keys.items()}
    expected_keys[0]["values"]["ENV_SUNLIGHT_COLOR"]=bgr(cool)
    assert keyframes(env)==expected_keys,(keyframes(env),expected_keys)
    cool_image=render(camera,0)
    assert all(cool_image[r]!=first_img[r] for r in ("standard","realistic"))
    assert render(camera,10)==second_img
    capture(window,opts.screenshot.with_name("sunlight-temperature-timeline.png"))
    assert call("project_action",action="save")["saved"]
    press("8000",0)
    assert not call("get_app_state")["project_changed"]
    assert keyframes(env)==expected_keys
    assert call("history_action",action="undo")["ok"]
    assert keyframes(env)==before_keys and render(camera,0)==first_img and render(camera,10)==second_img
    assert call("history_action",action="redo")["ok"]
    assert keyframes(env)==expected_keys and render(camera,0)==cool_image and render(camera,10)==second_img
    assert call("history_action",action="undo")["ok"]
    call("set_timeline_values",save_id=env,frame=0,values={"ENV_SUNLIGHT_COLOR":cool})
    assert keyframes(env)==expected_keys and render(camera,0)==cool_image and render(camera,10)==second_img
    assert call("project_action",action="save")["saved"]
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready()
    assert keyframes(env)==expected_keys and render(camera,0)==cool_image and render(camera,10)==second_img
    print("SUNLIGHT_TIMELINE_KELVIN",cool,first_img,cool_image,second_img,flush=True)

print("native physical sunlight temperature presets match existing Kelvin RGB and direct typed edits, base and environment keys, exact undo redo and reopen")
