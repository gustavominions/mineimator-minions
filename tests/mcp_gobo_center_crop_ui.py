import argparse
import base64
import hashlib
import io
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

from PIL import Image, ImageGrab

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--editor-pid", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--screenshot", required=True, type=Path)
opts = parser.parse_args()
assert os.environ.get("MINEIMATOR_GOBO_CROP_UI_QA") == "1"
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
    parser.error("physical gobo crop fixture requires Windows or Linux X11")

def panel(offset):
    try:
        return tuple(map(int, trace(r"GOBO_UI_PANEL wid=(\d+) x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+)", offset)))
    except AssertionError:
        try:
            capture(current_window(), opts.screenshot.with_name("gobo-crop-panel-failure.png"))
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
            r"GOBO_UI_CONTROL " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) visible=(\d+)", offset))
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
    capture(window, opts.screenshot.with_name("gobo-crop-scroll-failure.png"))
    raise AssertionError(f"could not scroll to native {name} gobo crop button")

def press(name, changed):
    window, x, y = control(name)
    offset = opts.trace.stat().st_size
    click(window, x, y)
    trace(r"(GOBO_UI_ACTION " + re.escape(name) + r" changed=" + str(changed) + r")", offset)
    return window

def ready():
    return wait_for(lambda: (s if (s:=call("get_app_state"))["assets_ready"] and s["render_queue"]["editor_idle"] and not s["window_state"] and not s["placing"] else None),"native scene ready",180)

def render(camera, frame=0):
    state=ready()
    images={}
    for renderer in ("standard","realistic","quick"):
        result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer=renderer,
                    frame=frame,width=256,height=256,samples=2)
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png[:8]==bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II",png[16:24])==(256,256)
        images[renderer]=png
    assert call("get_app_state")==state
    return images

def timeline(sid):
    return call("get_timeline",save_id=sid)

def keyframes(sid):
    return {int(k["frame"]):{"values":k["values"],"curve":k["curve"],"channel_curves":k.get("channel_curves")}
            for k in timeline(sid)["keyframes"]}

def hashes(images):
    return {renderer:hashlib.sha256(png).hexdigest() for renderer,png in images.items()}

def select_key(sid,frame):
    call("set_playback",marker=frame,playing=False)
    call("select_timelines",save_ids=[sid])
    offset=opts.trace.stat().st_size
    saved=call("project_action",action="save")
    assert saved["saved"]
    trace(r"(GOBO_UI_SETUP frame="+str(frame)+r")",offset)
    return Path(saved["path"])

def gobo(sid,**kw):
    return call("configure_light_gobo",save_id=sid,frame=0,**kw)

def undo(action):
    assert call("history_action",action=action)["ok"]

def crop_state(sid,offset,repeat):
    actual=gobo(sid)
    assert actual["offset"]==offset and actual["repeat"]==repeat and actual["texture_ready"],actual
    return actual

def unchanged_other_keys(before,after):
    a=json.loads(json.dumps(before))
    b=json.loads(json.dumps(after))
    for keys in (a,b):
        for field in ("LIGHT_SPOT_GOBO_H_OFFSET","LIGHT_SPOT_GOBO_V_OFFSET",
                      "LIGHT_SPOT_GOBO_H_REPEAT","LIGHT_SPOT_GOBO_V_REPEAT"):
            keys["0"]["values"].pop(field,None)
    assert a==b,(a,b)

def footprint(off,lit):
    a=Image.open(io.BytesIO(off["standard"])).convert("RGB")
    b=Image.open(io.BytesIO(lit["standard"])).convert("RGB")
    assert a.size==b.size==(256,256)
    delta=[max(y-x for x,y in zip(p,q)) for p,q in zip(a.getdata(),b.getdata())]
    peak=max(delta)
    assert peak>24,peak
    points=[(i%256,i//256) for i,v in enumerate(delta) if v>=max(16,peak*.3)]
    assert len(points)>64
    left,right=min(x for x,y in points),max(x for x,y in points)
    top,bottom=min(y for x,y in points),max(y for x,y in points)
    w,h=right-left+1,bottom-top+1
    assert min(w,h)>8 and 0<left<=right<255 and 0<top<=bottom<255,(left,top,right,bottom)
    return max(w,h)/min(w,h),(left,top,right,bottom)

ready()
with tempfile.TemporaryDirectory(prefix="minions-gobo-crop-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="gobo crop fixture",folder=str(root/"project"))
    camera=call("create_object",type="camera",name="top camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,0,200],target=[0,0,0])
    call("set_timeline_values",save_id=camera,values={"ROT_X":90,"ROT_Z":0,"CAM_FOV":60})
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1)
    call("create_object",type="cube",name="floor",values={"POS_Z":-6,"SCA_X":10,"SCA_Y":10,
         "SCA_Z":.25,"RGB_MUL":"#808080"})
    area=call("create_object",type="area_light",name="area projector",values={"POS_Z":80,
         "ROT_X":90,"ROT_Z":0,"LIGHT_RANGE":200,"LIGHT_STRENGTH":3,"LIGHT_AREA_SIZE_X":80,
         "LIGHT_AREA_SIZE_Z":80,"LIGHT_COLOR":"#FFFFFF"})["save_id"]
    spot=call("create_object",type="spot_light",name="spot projector",values={"POS_Y":-40,
         "POS_Z":80,"LIGHT_RANGE":200,"LIGHT_STRENGTH":3,"LIGHT_SPOT_RADIUS":60,
         "LIGHT_SPOT_SHARPNESS":.5,"LIGHT_COLOR":"#FFFFFF"},look_at=[0,0,0])["save_id"]
    angles=timeline(spot)["values"]
    call("set_timeline_values",save_id=spot,values={axis:round(angles.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
    mask=Image.new("RGBA",(64,32))
    mask.putdata([(255,255,255,255) if (x+.5-32)**2+(y+.5-16)**2<=49 else (0,0,0,255)
                  for y in range(32) for x in range(64)])
    texture=root/"circle-gobo.png"
    mask.save(texture)
    res=call("import_asset",path=str(texture),type="texture")
    assert res["ready"]
    for sid in (area,spot):
        call("add_keyframe",save_id=sid,frame=0)
        call("add_keyframe",save_id=sid,frame=10,values={"LIGHT_STRENGTH":1.5})
        assert gobo(sid,texture_save_id=res["save_id"],offset=[0,0],repeat=[1,1])["texture_ready"]
        call("configure_light_gobo",save_id=sid,frame=10,texture_save_id=res["save_id"],offset=[.1,.2],repeat=[.5,.75])
        call("set_timeline_flags",save_id=sid,hide=True)
    all_off=render(camera)
    reports={}
    for name,sid,width,height,shape,offset,repeat,check_aspect in (
        ("area-square",area,80,80,"rectangle",[.25,0],[.5,1],True),
        ("area-wide",area,80,20,"rectangle",[0,.25],[1,.5],True),
        ("area-disk",area,80,20,"disk",[.25,0],[.5,1],True),
        ("spot",spot,None,None,None,[.25,0],[.5,1],False)):
        other=spot if sid==area else area
        call("set_timeline_flags",save_id=other,hide=True)
        if shape:
            result=call("set_area_light_shape",save_id=sid,shape=shape)
            assert result["shape"]==shape
            call("set_timeline_values",save_id=sid,frame=0,values={"LIGHT_AREA_SIZE_X":width,"LIGHT_AREA_SIZE_Z":height})
        assert gobo(sid,offset=[0,0],repeat=[1,1])["texture_ready"]
        call("set_timeline_flags",save_id=sid,hide=False)
        path=select_key(sid,0)
        before=keyframes(sid)
        neighbor=keyframes(other)
        stretched=render(camera)
        later=render(camera,10)
        window=press("crop",1)
        fitted_keys=keyframes(sid)
        crop_state(sid,offset,repeat)
        unchanged_other_keys(before,fitted_keys)
        assert keyframes(other)==neighbor
        fitted=render(camera)
        assert all(stretched[r]!=fitted[r] for r in ("standard","realistic")),(name,hashes(stretched),hashes(fitted))
        assert render(camera,10)==later
        if check_aspect:
            before_ratio,before_box=footprint(all_off,stretched)
            after_ratio,after_box=footprint(all_off,fitted)
            print("GOBO_CROP_FOOTPRINT",name,before_ratio,after_ratio,before_box,after_box,flush=True)
            assert before_ratio>1.5 and after_ratio<1.25,(name,before_ratio,after_ratio,before_box,after_box)
        capture(window,opts.screenshot.with_name("gobo-crop-"+name+".png"))
        path=select_key(sid,0)
        state=ready()
        press("crop",0)
        assert ready()==state and not state["project_changed"] and keyframes(sid)==fitted_keys
        undo("undo")
        assert keyframes(sid)==before and render(camera)==stretched
        undo("redo")
        assert keyframes(sid)==fitted_keys and render(camera)==fitted
        undo("undo")
        direct=gobo(sid,offset=offset,repeat=repeat)
        assert direct["changed"] and keyframes(sid)==fitted_keys and render(camera)==fitted
        assert keyframes(other)==neighbor and render(camera,10)==later
        reports[name]={"stretch":hashes(stretched),"fit":hashes(fitted),"frame10":hashes(later)}
    call("set_timeline_flags",save_id=spot,hide=True)
    call("set_area_light_shape",save_id=area,shape="rectangle")
    call("set_timeline_values",save_id=area,frame=0,values={"LIGHT_AREA_SIZE_X":80,"LIGHT_AREA_SIZE_Z":40})
    gobo(area,offset=[0,0],repeat=[1,1])
    call("set_timeline_flags",save_id=area,hide=False)
    select_key(area,0)
    match=keyframes(area)
    state=ready()
    press("crop",0)
    assert ready()==state and not state["project_changed"] and keyframes(area)==match
    call("set_timeline_flags",save_id=area,hide=True)
    call("set_area_light_shape",save_id=area,shape="disk")
    call("set_timeline_values",save_id=area,frame=0,values={"LIGHT_AREA_SIZE_X":0})
    select_key(area,0)
    zero=keyframes(area)
    state=ready()
    press("crop",0)
    assert ready()==state and not state["project_changed"] and keyframes(area)==zero
    call("set_timeline_values",save_id=area,frame=0,values={"LIGHT_AREA_SIZE_X":80})
    call("set_timeline_flags",save_id=area,hide=False)
    select_key(area,0)
    press("crop",1)
    final_keys={sid:keyframes(sid) for sid in (area,spot)}
    final=render(camera)
    path=select_key(area,0)
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready()
    assert {sid:keyframes(sid) for sid in (area,spot)}==final_keys and render(camera)==final
    print("GOBO_CROP_PNG",json.dumps(reports,sort_keys=True),flush=True)
    print("native physical gobo center crop preserves texture aspect on spot, rectangle and disk, exact direct MCP PNGs, keys, bounds, undo redo and reopen",flush=True)
