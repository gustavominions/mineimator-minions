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
assert os.environ.get("MINEIMATOR_AREA_DISK_UI_QA") == "1"
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                       "params":{"name":name,"arguments":args}}).encode()
    req = urllib.request.Request(url,body,headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError",False), (name,result)
    return result if raw else json.loads(result["content"][0]["text"])

def wait_for(predicate, label, timeout=20):
    deadline = time.monotonic()+timeout
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(.1)
    raise AssertionError(f"timed out: {label}")

def trace(pattern, offset):
    def read():
        with opts.trace.open("rb") as stream:
            stream.seek(offset)
            matches = re.findall(pattern, stream.read().decode(errors="replace"))
        return matches[-1] if matches else None
    return wait_for(read,pattern)

if sys.platform == "win32":
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.WinDLL("user32",use_last_error=True)
    user32.SetProcessDpiAwarenessContext.argtypes = [ctypes.c_void_p]
    user32.SetProcessDpiAwarenessContext.restype = wintypes.BOOL
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.GetClientRect.argtypes = [wintypes.HWND,ctypes.POINTER(wintypes.RECT)]
    user32.ClientToScreen.argtypes = [wintypes.HWND,ctypes.POINTER(wintypes.POINT)]
    user32.SetCursorPos.argtypes = [ctypes.c_int,ctypes.c_int]
    user32.SetForegroundWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.restype = wintypes.UINT
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND,ctypes.POINTER(wintypes.DWORD)]
    user32.mouse_event.argtypes = [wintypes.DWORD,wintypes.DWORD,wintypes.DWORD,wintypes.DWORD,ctypes.c_size_t]

    def owned(window):
        hwnd = int(window)
        pid = wintypes.DWORD()
        assert user32.GetWindowThreadProcessId(hwnd,ctypes.byref(pid)) and pid.value == opts.editor_pid
        assert user32.GetDpiForWindow(hwnd) == 96
        return hwnd

    def focus(window):
        hwnd = owned(window)
        user32.SetForegroundWindow(hwnd)
        wait_for(lambda:user32.GetForegroundWindow()==hwnd,"foreground editor window")

    def bounds(window):
        hwnd = owned(window)
        rect = wintypes.RECT()
        origin = wintypes.POINT()
        assert user32.GetClientRect(hwnd,ctypes.byref(rect))
        assert user32.ClientToScreen(hwnd,ctypes.byref(origin))
        return origin.x,origin.y,rect.right-rect.left,rect.bottom-rect.top

    def click(window,x,y):
        hwnd = owned(window)
        focus(hwnd)
        ox,oy,w,h = bounds(hwnd)
        assert 0 <= x < w and 0 <= y < h
        assert user32.SetCursorPos(ox+x,oy+y)
        time.sleep(.15)
        assert user32.GetForegroundWindow()==hwnd
        user32.mouse_event(2,0,0,0,0)
        try:
            time.sleep(.15)
        finally:
            user32.mouse_event(4,0,0,0,0)

    def capture(window,path):
        focus(window)
        x,y,w,h = bounds(window)
        image = ImageGrab.grab(bbox=(x,y,x+w,y+h),all_screens=True).convert("RGB")
        assert image.size == (w,h) and len(set(image.getdata())) > 16
        image.save(path)

elif sys.platform == "linux":
    assert os.environ.get("DISPLAY") and os.environ.get("XAUTHORITY")
    def command(*args):
        return subprocess.check_output(["xdotool",*map(str,args)],text=True,timeout=5).strip()

    def owned(window):
        hwnd = int(window)
        assert int(command("getwindowpid",hwnd)) == opts.editor_pid
        return hwnd

    def focus(window):
        hwnd = owned(window)
        command("windowfocus","--sync",hwnd)
        wait_for(lambda:int(command("getwindowfocus")) == hwnd,"focused editor window")

    def bounds(window):
        hwnd = owned(window)
        values = dict(line.split("=",1) for line in command("getwindowgeometry","--shell",hwnd).splitlines() if "=" in line)
        return tuple(int(values[key]) for key in ("X","Y","WIDTH","HEIGHT"))

    def click(window,x,y):
        hwnd = owned(window)
        focus(hwnd)
        _,_,w,h = bounds(hwnd)
        assert 0 <= x < w and 0 <= y < h
        command("mousemove","--window",hwnd,x,y)
        time.sleep(.15)
        assert int(command("getwindowfocus")) == hwnd
        command("mousedown",1)
        try:
            time.sleep(.15)
        finally:
            command("mouseup",1)

    def capture(window,path):
        focus(window)
        x,y,w,h = bounds(window)
        image = ImageGrab.grab(bbox=(x,y,x+w,y+h),xdisplay=os.environ["DISPLAY"]).convert("RGB")
        assert image.size == (w,h) and len(set(image.getdata())) > 16
        image.save(path)
else:
    parser.error("physical area light fixture requires Windows or Linux X11")

def control(offset,current):
    pattern = r"AREA_DISK_UI_CONTROL wid=(\d+) x=(-?\d+) y=(-?\d+) visible=1 disk=" + str(current)
    window,x,y = map(int,trace(pattern,offset))
    owned(window)
    return window,x,y

def select(area,current):
    offset = opts.trace.stat().st_size
    assert call("select_timelines",save_ids=[area])["selected_count"] == 1
    return control(offset,current)

def press(area,current):
    window,x,y = select(area,current)
    offset = opts.trace.stat().st_size
    click(window,x,y)
    trace(r"(AREA_DISK_UI_ACTION disk=" + str(1-current) + r" changed=1)",offset)
    control(offset,1-current)
    return window

def render(camera):
    result = {}
    for renderer in ("standard","realistic","quick"):
        reply = call("render_camera_frame",raw=True,renderer=renderer,camera_save_id=camera,
                     frame=0,width=256,height=256,samples=2)
        png = base64.b64decode(reply["content"][1]["data"],validate=True)
        assert png[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II",png[16:24]) == (256,256)
        result[renderer] = hashlib.sha256(png).hexdigest()
    return result

def shape(sid):
    info = call("get_timeline",save_id=sid)
    return info["area_light_shape"],info["values"]

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-area-disk-ui-") as tmp:
    call("project_action",action="new",name="area disk ui fixture",folder=tmp)
    camera = call("create_object",type="camera",name="top camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,0,200],target=[0,0,0])
    call("set_timeline_values",save_id=camera,values={"ROT_X":90,"ROT_Z":0,"CAM_FOV":60})
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#101010",
         ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False)
    floor = call("create_object",type="cube",name="floor",values={"POS_Z":-6,"SCA_X":10,"SCA_Y":10,
                "SCA_Z":.25,"RGB_MUL":"#808080"})["save_id"]
    area = call("create_object",type="area_light",name="projector",values={"POS_Z":80,"ROT_X":90,"ROT_Z":0,
                "LIGHT_RANGE":200,"LIGHT_STRENGTH":3,"LIGHT_COLOR":"#FFFFFF","LIGHT_AREA_SIZE_X":80,
                "LIGHT_AREA_SIZE_Z":48})["save_id"]
    call("set_playback",marker=0,playing=False)
    wait_for(lambda:call("get_app_state")["render_queue"]["editor_idle"],"editor idle")
    initial = shape(area)
    assert initial[0] == "rectangle"
    rectangle = render(camera)
    assert call("project_action",action="save")["saved"]
    assert not call("get_app_state")["project_changed"]
    window = press(area,0)
    assert shape(area) == ("disk",initial[1]) and call("get_app_state")["project_changed"]
    disk = render(camera)
    assert all(disk[r] != rectangle[r] for r in ("standard","realistic"))
    capture(window,opts.screenshot)
    call("select_timelines",save_ids=[floor])
    assert call("history_action",action="undo")["ok"] and shape(area) == initial
    assert render(camera) == rectangle
    assert call("history_action",action="redo")["ok"] and shape(area) == ("disk",initial[1])
    assert render(camera) == disk
    saved = call("project_action",action="save")
    document = json.loads(Path(saved["path"]).read_bytes())
    assert document["format"] == 42 and [t["id"] for t in document["timelines"] if t.get("area_disk")] == [area]
    assert call("project_action",action="open",path=saved["path"])["loaded"]
    wait_for(lambda:call("get_app_state")["render_queue"]["editor_idle"],"reloaded editor idle")
    assert shape(area) == ("disk",initial[1]) and render(camera) == disk
    press(area,1)
    assert shape(area) == initial and render(camera) == rectangle
    saved = call("project_action",action="save")
    document = json.loads(Path(saved["path"]).read_bytes())
    assert document["format"] == 38 and all("area_disk" not in t for t in document["timelines"])

print("native physical area projection switch, exact values/images, history and format preservation passed")
