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


user32.keybd_event.argtypes = [wintypes.BYTE,wintypes.BYTE,wintypes.DWORD,ctypes.c_size_t]

def escape(down):
    user32.keybd_event(0x1b,0,0 if down else 2,0)

def visible(pattern, margin, offset):
    data = event(pattern, offset, stable=True)
    focus(data[0])
    for _ in range(8):
        y, top, bottom = map(float,(data[2],data[-2],data[-1]))
        if top+margin <= y <= bottom-margin:
            return data
        mouse(data[0],data[1],(top+bottom)/2)
        offset=opts.trace.stat().st_size
        wheel("5" if y>bottom-margin else "4", steps=2 if abs(y-(top+bottom)/2)>120 else 1)
        data=event(pattern,offset,stable=True,accept=lambda h:abs(float(h[2])-y)>2)
    raise AssertionError(("control remains clipped",data))


def control(number):
    pattern=rf"V4_CONTROL id={number} wid=(\d+) x=([0-9.]+) y=([0-9.]+) w=([0-9.]+) h=([0-9.]+) top=([0-9.]+) bottom=([0-9.]+)"
    data=visible(pattern,40 if number==0 else 20,opts.trace.stat().st_size)
    window,x,y,*_=data
    focus(window)
    mouse(window,x,y)
    offset=opts.trace.stat().st_size
    button(True)
    try:
        event(rf"(V4_ACTION id={number})",offset)
    finally:
        button(False)


HANDLE=r"V4_HANDLE wid=(\d+) x=([0-9.]+) y=([0-9.]+) w=([0-9.]+) h=([0-9.]+) rgb=(\d+),(\d+),(\d+) top=([0-9.]+) bottom=([0-9.]+)"


def handle():
    return visible(HANDLE,20,opts.trace.stat().st_size)


def authored(tl):
    return [{k:v for k,v in key.items() if k not in ("id","selected")} for key in call("get_timeline",save_id=tl)["keyframes"]]


def selected(tl):
    return [k["frame"] for k in call("get_timeline",save_id=tl)["keyframes"] if k["selected"]]


def curves(tl):
    return next(k.get("channel_curves",{}) for k in authored(tl) if k["frame"]==10)


def progress(first,second,t):
    def cubic(a,b,p):
        aa=a*p
        bb=a+(b-a)*p
        cc=b+(1-b)*p
        ab=aa+(bb-aa)*p
        bc=bb+(cc-bb)*p
        return ab+(bc-ab)*p
    lo,hi,p=0.,1.,.5
    x=cubic(first[0],second[0],p)
    for _ in range(10):
        if abs(t-x)<.001:
            break
        if t>x: lo=p
        else: hi=p
        p=(lo+hi)/2
        x=cubic(first[0],second[0],p)
    return cubic(first[1],second[1],p)


def drag(data,cancel=False):
    window,x,y,w,h,*_=data
    focus(window)
    mouse(window,x,y)
    offset=opts.trace.stat().st_size
    button(True)
    try:
        event(r"(V4_BEGIN handle=0)",offset)
        offset=opts.trace.stat().st_size
        mouse(window,float(x),float(y)-float(h)*.3)
        draft=event(r"V4_DRAFT in=([-+0-9.eE]+),([-+0-9.eE]+) out=([-+0-9.eE]+),([-+0-9.eE]+)",
            offset,accept=lambda p:float(p[1])>.45)
        if cancel:
            offset=opts.trace.stat().st_size
            escape(True)
            try:
                event(r"(V4_CANCEL)",offset)
            finally:
                escape(False)
        else:
            offset=opts.trace.stat().st_size
    finally:
        button(False)
    if not cancel:
        event(r"(V4_COMMIT)",offset)
    return [[float(draft[0]),float(draft[1])],[float(draft[2]),float(draft[3])]]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-v4-curves-") as tmp:
    call("project_action",action="new",name="independent-gui-test",folder=tmp)
    tl=call("create_object",type="cube",name="channel-target")["save_id"]
    bystander=call("create_object",type="cube",name="bystander")["save_id"]
    for frame, x, z in ((0,0,10),(10,80,20),(20,120,100),(30,160,180)):
        for target in (tl,bystander):
            call("add_keyframe",save_id=target,frame=frame,values={"POS_X":x,"POS_Y":x+10,"POS_Z":z})
    call("set_keyframe_channel_curve",save_id=tl,frame=10,channel="POS_Z",ease_in=[.25,0],ease_out=[.75,0])
    before=authored(tl)
    other=authored(bystander)
    call("select_timelines",save_ids=[tl])
    call("set_playback",marker=0,playing=False)
    control(0)
    assert call("get_app_state")["timeline_marker"]==10 and selected(tl)==[10]
    control(1)
    control(2)
    control(3)
    enabled=authored(tl)
    assert curves(tl)=={"POS_Z":[[.25,0],[.75,0]],"POS_X":[[.25,.25],[.75,.75]]}
    assert authored(bystander)==other
    data=handle()
    capture(opts.screenshot,data)
    changed=drag(data)
    after=authored(tl)
    assert changed[0][1]>.45 and changed[1]==[.75,.75]
    assert curves(tl)=={"POS_Z":[[.25,0],[.75,0]],"POS_X":changed}, curves(tl)
    assert authored(bystander)==other and selected(tl)==[10]
    moved=handle()
    capture(opts.screenshot.with_stem(opts.screenshot.stem+"-edited"),moved)
    assert opts.screenshot.read_bytes()!=opts.screenshot.with_stem(opts.screenshot.stem+"-edited").read_bytes()
    call("set_playback",marker=15,playing=False)
    values=call("get_timeline",save_id=tl)["values"]
    assert abs(values["POS_X"]-(80+40*progress(*changed,.5)))<1e-9, values
    assert values["POS_Y"]==110 and values["POS_Z"]==30, values
    call("set_playback",marker=10,playing=False)
    call("history_action",action="undo")
    assert authored(tl)==enabled
    call("history_action",action="redo")
    assert authored(tl)==after
    if selected(tl)!=[10] or call("get_app_state")["timeline_marker"]!=10:
        control(0)
    control(4)
    assert authored(tl)==before
    call("history_action",action="undo")
    assert authored(tl)==after
    call("history_action",action="redo")
    assert authored(tl)==before
    call("history_action",action="undo")
    assert authored(tl)==after
    if selected(tl)!=[10] or call("get_app_state")["timeline_marker"]!=10:
        control(0)
    data=handle()
    drag(data,cancel=True)
    assert authored(tl)==after
    call("history_action",action="undo")
    assert authored(tl)==enabled
    call("history_action",action="redo")
    assert authored(tl)==after
    assert authored(bystander)==other
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert authored(tl)==after and authored(bystander)==other
print("native independent channel mouse edit, clear, escape cancel, exact playback and single history verified")
