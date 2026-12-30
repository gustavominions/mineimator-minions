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

def mouse(window, x, y, action=None):
    cmd = ["xdotool", "mousemove", "--window", window, str(round(float(x))), str(round(float(y)))]
    if action:
        cmd.extend(action)
    subprocess.run(cmd, check=True, timeout=5)


def focus(window):
    subprocess.run(["xdotool", "windowfocus", "--sync", window],check=True,timeout=5)

def button(down):
    subprocess.run(["xdotool","mousedown" if down else "mouseup","1"],check=True,timeout=5)

def wheel(direction,steps=3):
    subprocess.run(["xdotool","click","--repeat",str(steps),"--delay","100",direction],check=True,timeout=5)

def escape(down):
    subprocess.run(["xdotool","keydown" if down else "keyup","Escape"],check=True,timeout=5)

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
