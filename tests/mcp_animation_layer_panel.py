import argparse
import os
import subprocess
import sys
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


def call(name, /, *, raw=False, **args):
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
    return result if raw else json.loads(result["content"][0]["text"])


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
    user32.GetCursorPos.argtypes = [ctypes.POINTER(wintypes.POINT)]
    user32.GetClipCursor.argtypes = [ctypes.POINTER(wintypes.RECT)]
    user32.WindowFromPoint.argtypes = [wintypes.POINT]
    user32.WindowFromPoint.restype = wintypes.HWND
    user32.GetAncestor.argtypes = [wintypes.HWND, wintypes.UINT]
    user32.GetAncestor.restype = wintypes.HWND
    user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.IsZoomed.argtypes = [wintypes.HWND]
    user32.GetSystemMetrics.argtypes = [ctypes.c_int]
    user32.SetForegroundWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.restype = wintypes.UINT
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.IsWindowVisible.restype = wintypes.BOOL
    user32.mouse_event.argtypes = [wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_size_t]
    user32.keybd_event.argtypes = [wintypes.BYTE, wintypes.BYTE, wintypes.DWORD, ctypes.c_size_t]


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
        origin = wintypes.POINT(0, 0)
        assert user32.GetClientRect(hwnd, ctypes.byref(rect))
        assert user32.ClientToScreen(hwnd, ctypes.byref(origin))
        return origin.x, origin.y, rect.right - rect.left, rect.bottom - rect.top


    def cursor_state():
        position = wintypes.POINT()
        assert user32.GetCursorPos(ctypes.byref(position))
        clip = wintypes.RECT()
        assert user32.GetClipCursor(ctypes.byref(clip))
        hit = user32.WindowFromPoint(position)
        root = user32.GetAncestor(hit, 2) if hit else None
        return (position.x, position.y), int(root or 0), (clip.left, clip.top, clip.right, clip.bottom)


    def move(window, x, y, *, client=False):
        hwnd = owned(window)
        focus(hwnd)
        ox, oy, width, height = bounds(hwnd)
        x, y = int(x), int(y)
        if client:
            x, y = x + ox, y + oy
        assert ox <= x < ox + width and oy <= y < oy + height, (x, y, ox, oy, width, height)
        vx, vy, vw, vh = (user32.GetSystemMetrics(i) for i in (76, 77, 78, 79))
        assert vx <= x < vx + vw and vy <= y < vy + vh, (x, y, vx, vy, vw, vh)
        assert user32.SetCursorPos(x, y)
        time.sleep(0.15)
        actual, root, clip = cursor_state()
        assert actual == (x, y) and root == hwnd, ("physical cursor did not hit owned window", (x,y), actual, root, hwnd, clip)
        assert user32.GetForegroundWindow() == hwnd


    def click(window, x, y, *, client=False):
        move(window, x, y, client=client)
        user32.mouse_event(2, 0, 0, 0, 0)
        try:
            time.sleep(0.1)
        finally:
            user32.mouse_event(4, 0, 0, 0, 0)
        time.sleep(0.15)


    def click_toolbar(window, x, y):
        hwnd = owned(window)
        user32.ShowWindow(hwnd, 3)
        wait_for(lambda: user32.IsWindowVisible(hwnd) and user32.IsZoomed(hwnd), "owned main window maximized")
        focus(hwnd)
        wait_editor_idle()
        offset = opts.trace.stat().st_size
        def settled_toolbar():
            with opts.trace.open("rb") as stream:
                stream.seek(offset)
                rows = [row for row in re.findall(r"ANIM_LAYER_BUTTON wid=(\d+) x=(\d+) y=(\d+)",
                                                    stream.read().decode(errors="replace"))
                        if int(row[0]) == hwnd]
            return rows[-1] if len(rows) >= 2 and rows[-1] == rows[-2] else None
        row = wait_for(settled_toolbar,"fresh maximized native toolbar position")
        x, y = map(int, row[1:])
        try:
            move(hwnd, x-1, y, client=True)
            offset = opts.trace.stat().st_size
            move(hwnd, x, y, client=True)
            print("native Windows toolbar cursor", json.dumps({"client":bounds(hwnd),"target":[x,y],
                 "cursor":cursor_state(),"foreground":int(user32.GetForegroundWindow() or 0)}),flush=True)
            trace(r"(ANIM_LAYER_BUTTON_HOVER)", offset)
        except Exception:
            try:
                print("native Windows toolbar failure", json.dumps({"client":bounds(hwnd),"target":[x,y],
                     "cursor":cursor_state(),"foreground":int(user32.GetForegroundWindow() or 0)}),flush=True)
            except Exception as exc:
                print("native Windows toolbar pointer diagnostics failed",repr(exc),flush=True)
            try:
                ox, oy, width, height = bounds(hwnd)
                ImageGrab.grab(bbox=(ox,oy,ox+width,oy+height),all_screens=True).convert("RGB").save(
                    opts.screenshot.with_name("animation-layer-panel-toolbar-failure.png"))
            except Exception as exc:
                print("native Windows toolbar diagnostic image failed",repr(exc),flush=True)
            raise
        offset = opts.trace.stat().st_size
        user32.mouse_event(2, 0, 0, 0, 0)
        try:
            trace(r"(ANIM_LAYER_BUTTON_DOWN)", offset)
        finally:
            user32.mouse_event(4, 0, 0, 0, 0)
        trace(r"(ANIM_LAYER_BUTTON_OPEN)", offset)


    def control(window, name, enabled=1):
        match = trace(r"ANIM_LAYER_UI " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(\d+)",
                      accept=lambda item: int(item[0]) == int(window) and int(item[3]) == enabled)
        assert match[0] == str(window)
        return int(match[1]), int(match[2])


    def click_control(window, name):
        x, y = control(window, name)
        click(window, x, y)


    def key(vk, down):
        user32.keybd_event(vk, 0, 0 if down else 2, 0)


    def set_text(window, name, value):
        x, y = control(window, name)
        click(window, x, y)
        assert user32.GetForegroundWindow() == owned(window)
        key(0x11, True)
        try:
            key(0x41, True)
            key(0x41, False)
        finally:
            key(0x11, False)
        for ch in value:
            vk = 0xBE if ch == "." else ord(ch.upper())
            key(vk, True)
            key(vk, False)
        time.sleep(0.15)


    def capture(window, path):
        focus(window)
        x, y, w, h = bounds(window)
        assert w >= 300 and h >= 200
        image = ImageGrab.grab(bbox=(x, y, x+w, y+h), all_screens=True).convert("RGB")
        assert image.size == (w, h) and len(set(image.getdata())) > 16
        image.save(path)


    def visible(window):
        return bool(user32.IsWindowVisible(int(window)))
elif sys.platform == "linux":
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
else:
    parser.error("native animation panel fixture requires Windows or Linux X11")


def accept_clip_file(window, path, save):
    path=path.resolve()
    set_text(window,"fileName",str(path) if sys.platform=="linux" else path.name)
    trace(r"ANIM_LAYER_FILE_SELECTION wid=(\d+) path=([0-9a-f]+) enabled=(\d+) exists=(\d+)",
          accept=lambda row: int(row[0])==int(window) and row[2]=="1" and row[3]==("0" if save else "1")
          and Path(bytes.fromhex(row[1]).decode("utf-8")).resolve()==path)
    offset=opts.trace.stat().st_size
    if sys.platform=="linux":
        command("windowraise",owned(window))
        focus(window)
        command("key","--clearmodifiers","Return")
    else:
        click_control(window,"fileAccept")
    try:
        trace(r"ANIM_LAYER_FILE_ACCEPTED wid=(\d+) save=(\d+)",offset,
              accept=lambda row: int(row[0])==int(window) and row[1]==("1" if save else "0"))
        wait_for(lambda: not visible(window),"native animation clip file chooser closed")
    except AssertionError:
        if visible(window):
            try:
                capture(window,opts.screenshot.with_name("animation-clip-chooser-failure.png"))
            except Exception:
                pass
        raise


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
    camera=call("create_object",type="camera",name="fade camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[10,-100,35],target=[10,0,8])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    graph={"version":10,"nodes":[{"id":1,"op":"scalar","value":2.5},
        {"id":2,"op":"scalar","value":1.5},{"id":3,"op":"scalar","value":2.0},
        {"id":4,"op":"fbm_noise","inputs":[1,2,3]}],"outputs":{"roughness":4}}
    graph_state=call("set_shader_graph",save_id=source,graph=graph)
    call("set_keyframe_channel_curve",save_id=source,frame=0,channel="POS_X",
         ease_in=[.2,.8],ease_out=[.7,.1])
    curve_state=call("get_timeline",save_id=source)["keyframes"][0]["channel_curves"]
    area=call("create_object",type="area_light",name="compat disk",
              values={"POS_X":1000,"LIGHT_STRENGTH":0})["save_id"]
    call("set_area_light_shape",save_id=area,shape="disk")
    actor=call("create_object",type="character",name="compat pose",values={"POS_X":1000})["save_id"]
    pose=call("pose_library",action="capture",save_id=actor,name="compat pose")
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
    offset = opts.trace.stat().st_size
    set_text(dialog, "clipName", "1234")
    click_control(dialog, "renameClip")
    trace(r"(ANIM_LAYER_WIDGET_ACTION rename_animation_layer_clip ok=1)", offset)
    trace(r"ANIM_LAYER_CLIP_LABEL id=" + re.escape(clip) + r" text=(1234)", offset)
    trace(r"ANIM_LAYER_INSTANCE_LABEL id=" + re.escape(layer["id"]) + r" text=(1\. 1234)", offset)
    assert tracks(target) == [layer]
    assert next(item for item in call("list_animation_layers")["clips"] if item["id"] == clip)["name"] == "1234"
    assert abs(call("get_timeline", save_id=target)["world_pos"][0] - (base + 7.5)) < 1e-6
    offset = opts.trace.stat().st_size
    call("history_action", action="undo")
    trace(r"ANIM_LAYER_CLIP_LABEL id=" + re.escape(clip) + r" text=(walk)", offset)
    trace(r"ANIM_LAYER_INSTANCE_LABEL id=" + re.escape(layer["id"]) + r" text=(1\. walk)", offset)
    offset = opts.trace.stat().st_size
    call("history_action", action="redo")
    trace(r"ANIM_LAYER_CLIP_LABEL id=" + re.escape(clip) + r" text=(1234)", offset)
    offset = opts.trace.stat().st_size
    call("rename_animation_layer_clip", clip_id=clip, new_name="5678")
    trace(r"ANIM_LAYER_CLIP_LABEL id=" + re.escape(clip) + r" text=(5678)", offset)
    trace(r"ANIM_LAYER_INSTANCE_LABEL id=" + re.escape(layer["id"]) + r" text=(1\. 5678)", offset)
    assert tracks(target) == [layer]
    offset = opts.trace.stat().st_size
    set_text(dialog, "cycles", "3")
    click_control(dialog, "update")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1 enabled=1)", offset)
    repeat = wait_for(lambda: tracks(target) and tracks(target)[0].get("cycles") == 3 and tracks(target), "real cycles spinbox")[0]
    assert repeat["id"] == layer["id"] and all(repeat[key] == value for key,value in layer.items())
    assert call("get_app_state")["timeline_length"] == 36
    for marker in (6, 16, 26):
        call("set_playback", marker=marker, playing=False)
        assert abs(call("get_timeline", save_id=target)["world_pos"][0] - (base+5)) < 1e-6
    call("history_action", action="undo")
    assert tracks(target) == [layer]
    call("history_action", action="redo")
    assert tracks(target) == [repeat]
    layer = repeat
    time.sleep(.75)
    assert tracks(target)==[layer] and call("get_app_state")["timeline_length"]==36
    offset=opts.trace.stat().st_size
    click_control(dialog,"layerFitEnd")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1)",offset)
    assert tracks(target)==[layer],tracks(target)
    state=call("set_playback",tempo=30,marker=0,playing=False)
    assert state["project_tempo"]==30,state
    print("native retimed project timeline length",call("get_app_state")["timeline_length"],flush=True)
    assert tracks(target)==[layer]
    time.sleep(.75)
    capture(dialog,opts.screenshot.with_name("animation-layer-panel-tempo-end.png"))
    assert call("project_action",action="save")["saved"]
    pristine_state=call("get_app_state")
    pristine_path=Path(pristine_state["project_file"])
    pristine_bytes=pristine_path.read_bytes()
    assert not pristine_state["project_changed"]
    offset=opts.trace.stat().st_size
    click_control(dialog,"layerFitEnd")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1)",offset)
    observed=tracks(target)
    unchanged=observed==[layer] and call("get_app_state")==pristine_state and pristine_path.read_bytes()==pristine_bytes
    print("native untouched end after tempo edit",json.dumps({"before":layer,"after":observed,"expected_end":21,"unchanged":unchanged},sort_keys=True),flush=True)
    if not unchanged:
        assert observed==[dict(layer,speed=1)],observed
        call("history_action",action="undo")
        assert tracks(target)==[layer]
    call("set_playback",tempo=60,marker=0,playing=False)
    time.sleep(.75)
    set_text(dialog,"layerEndFrame","16")
    call("set_playback",tempo=30,marker=0,playing=False)
    time.sleep(.75)
    assert tracks(target)==[layer]
    offset=opts.trace.stat().st_size
    click_control(dialog,"layerFitEnd")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1)",offset)
    assert tracks(target)==[dict(layer,speed=3)],tracks(target)
    capture(dialog,opts.screenshot.with_name("animation-layer-panel-explicit-end.png"))
    fitted_path=Path(call("project_action",action="save")["path"])
    fitted_doc=json.loads(fitted_path.read_bytes())
    persisted_track=next(row for row in fitted_doc["animation_layers"]["tracks"] if row["target"]==target)
    assert persisted_track["layers"]==tracks(target)
    call("history_action",action="undo")
    assert tracks(target)==[layer]
    call("history_action",action="redo")
    assert tracks(target)==[dict(layer,speed=3)]
    call("history_action",action="undo")
    assert tracks(target)==[layer]
    call("set_playback",tempo=60,marker=0,playing=False)
    assert call("get_app_state")["timeline_length"]==36
    print("native explicit end draft survives tempo change with exact history",flush=True)
    time.sleep(.75)
    call("set_playback",marker=10,playing=False)
    offset=opts.trace.stat().st_size
    click_control(dialog,"layerMoveToPlayhead")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1)",offset)
    moved=dict(layer,start=10)
    assert tracks(target)==[moved]
    offset=opts.trace.stat().st_size
    click_control(dialog,"layerFitEnd")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1)",offset)
    assert tracks(target)==[moved]
    call("history_action",action="undo")
    assert tracks(target)==[layer],"untouched endpoint after move added history"
    time.sleep(.75)
    set_text(dialog,"layerEndFrame","50")
    call("set_playback",marker=10,playing=False)
    offset=opts.trace.stat().st_size
    click_control(dialog,"layerMoveToPlayhead")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1)",offset)
    assert tracks(target)==[moved]
    offset=opts.trace.stat().st_size
    click_control(dialog,"layerFitEnd")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1)",offset)
    fitted=dict(moved,speed=1.5)
    assert tracks(target)==[fitted],tracks(target)
    capture(dialog,opts.screenshot.with_name("animation-layer-panel-moved-end.png"))
    call("history_action",action="undo")
    assert tracks(target)==[moved]
    call("history_action",action="redo")
    assert tracks(target)==[fitted]
    call("history_action",action="undo")
    assert tracks(target)==[moved]
    call("history_action",action="undo")
    assert tracks(target)==[layer]
    print("native move to playhead refreshes untouched end and preserves explicit draft with exact history",flush=True)
    clip_file=Path(call("get_app_state")["project_folder"])/"clipasset.miclip"
    source_clip=next(item for item in call("list_animation_layers",include_keys=True)["clips"] if item["id"]==clip)
    content={k:v for k,v in source_clip.items() if k!="id"}
    offset=opts.trace.stat().st_size
    click_control(dialog,"saveClip")
    file_dialog,_,_,_=trace(r"ANIM_LAYER_UI fileName wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(1)",offset)
    accept_clip_file(file_dialog,clip_file,True)
    wait_for(clip_file.is_file,"native saved animation clip")
    clip_bytes=clip_file.read_bytes()
    assert json.loads(clip_bytes)=={"format":"mineimator-layer-clip","version":1,"clip":content}
    assert tracks(target)==[layer]
    offset=opts.trace.stat().st_size
    click_control(dialog,"loadClip")
    file_dialog,_,_,_=trace(r"ANIM_LAYER_UI fileName wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(1)",offset)
    accept_clip_file(file_dialog,clip_file,False)
    imported=wait_for(lambda: next((item for item in call("list_animation_layers",include_keys=True)["clips"]
         if item["id"]!=clip),None),"native imported animation clip")
    assert imported==dict(content,id=imported["id"]) and tracks(target)==[layer]
    call("history_action",action="undo")
    wait_for(lambda: len(call("list_animation_layers")["clips"])==1,"native clip import undo")
    call("history_action",action="redo")
    wait_for(lambda: any(item["id"]==imported["id"] for item in call("list_animation_layers")["clips"]),"native clip import redo")
    call("history_action",action="undo")
    assert tracks(target)==[layer] and clip_file.read_bytes()==clip_bytes
    print("native animation layer panel file save/load, source clip and undo passed",flush=True)
    second=call("set_animation_layer",save_id=target,clip_id=clip,start_frame=11,weight=0.5,mask=1)["layer_id"]
    stack=tracks(target)
    assert stack[0]==layer and stack[1]["id"]==second
    call("set_playback",marker=11,playing=False)
    offset=opts.trace.stat().st_size
    trace(r"ANIM_LAYER_INSTANCE_LABEL id="+re.escape(layer["id"])+r" text=(1\. 5678)",offset)
    click_control(dialog,"layerDown")
    wait_for(lambda: tracks(target)==stack[::-1],"native layer Move down")
    trace(r"ANIM_LAYER_INSTANCE_LABEL id="+re.escape(layer["id"])+r" text=(2\. 5678)",offset)
    click_control(dialog,"layerUp")
    wait_for(lambda: tracks(target)==stack,"native layer Move up")
    click_control(dialog,"layerSolo")
    wait_for(lambda: tracks(target)==[layer,dict(stack[1],enabled=False)],"native layer Solo selected")
    assert abs(call("get_timeline",save_id=target)["world_pos"][0]-(base+7.5))<1e-6
    click_control(dialog,"layerUnmuteAll")
    wait_for(lambda: tracks(target)==stack,"native layer Unmute all")
    call("history_action",action="undo")
    assert tracks(target)==[layer,dict(stack[1],enabled=False)]
    call("history_action",action="redo")
    assert tracks(target)==stack
    call("remove_animation_layer",save_id=target,layer_id=second)
    assert tracks(target)==[layer]
    print("native animation layer panel physical stack controls passed",flush=True)
    markers = (6, 9.75, 13.5, 28.5, 32.25, 36)
    neutral = {}
    for marker in markers:
        call("set_playback", marker=marker, playing=False)
        neutral[marker] = call("get_timeline", save_id=target)["world_pos"][0]
    def render_fade(frame):
        return call("render_camera_frame",raw=True,camera_save_id=camera,renderer="quick",
                    frame=frame,width=192,height=128,remove_background=True)["content"][1]["data"]
    old_pixels={marker:render_fade(marker) for marker in (6, 9.75)}
    set_text(dialog, "fadeIn", "80")
    set_text(dialog, "fadeOut", "25")
    invalid_before=call("get_app_state")
    offset=opts.trace.stat().st_size
    click_control(dialog,"update")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=0 enabled=1)",offset)
    assert tracks(target)==[layer] and call("get_app_state")==invalid_before
    set_text(dialog, "fadeIn", "25")
    set_text(dialog, "fadeOut", "25")
    offset = opts.trace.stat().st_size
    click_control(dialog, "update")
    trace(r"(ANIM_LAYER_WIDGET_ACTION set_animation_layer ok=1 enabled=1)", offset)
    faded = wait_for(lambda: tracks(target) and tracks(target)[0].get("fade_in") == 0.25 and tracks(target), "real fade controls")[0]
    assert faded == dict(layer, fade_in=0.25, fade_out=0.25, fade_curve="smoothstep")
    expected = {6:base, 9.75:base+(neutral[9.75]-base)*0.5, 13.5:neutral[13.5],
                28.5:neutral[28.5], 32.25:base+(neutral[32.25]-base)*0.5, 36:base}
    def check_fades():
        for marker, value in expected.items():
            call("set_playback", marker=marker, playing=False)
            assert abs(call("get_timeline", save_id=target)["world_pos"][0]-value)<1e-6
    check_fades()
    faded_pixels={marker:render_fade(marker) for marker in (6,9.75)}
    assert faded_pixels[6]!=old_pixels[6] and faded_pixels[9.75]!=old_pixels[9.75]
    call("history_action", action="undo")
    assert tracks(target)==[layer]
    for marker, value in neutral.items():
        call("set_playback", marker=marker, playing=False)
        assert call("get_timeline", save_id=target)["world_pos"][0]==value
    assert {marker:render_fade(marker) for marker in (6,9.75)}==old_pixels
    call("history_action", action="redo")
    assert tracks(target)==[faded]
    check_fades()
    path = call("project_action", action="save")["path"]
    persisted = json.loads(Path(path).read_bytes())
    assert persisted["format"] == 44 and persisted["animation_layers"]["version"] == 3
    assert persisted["pose_library"]["poses"]==[pose]
    assert next(row for row in persisted["timelines"] if row["id"]==area)["area_disk"] is True
    assert json.loads(next(row for row in persisted["timelines"] if row["id"]==source)["keyframes"]["0"]["CHANNEL_CURVES"])==curve_state
    call("project_action", action="open", path=path)
    wait_editor_idle()
    wait_for(lambda: not visible(dialog), "panel closed on project reset")
    assert tracks(target) == [faded]
    check_fades()
    assert {marker:render_fade(marker) for marker in (6,9.75)}==faded_pixels
    assert call("get_shader_graph",save_id=source)==graph_state
    assert call("get_timeline",save_id=source)["keyframes"][0]["channel_curves"]==curve_state
    assert call("get_timeline",save_id=area)["area_light_shape"]=="disk"
    assert call("pose_library",action="get",pose_id=pose["id"])==pose
    print("native animation layer fade panel, exact neutral undo and authored envelope persistence passed",flush=True)
    assert next(item for item in call("list_animation_layers")["clips"] if item["id"] == clip)["name"] == "5678"
    call("set_playback", marker=11, playing=False)
    expected_at_11 = base + 7.5 * ((5/7.5)**2 * (3-2*(5/7.5)))
    assert abs(call("get_timeline", save_id=target)["world_pos"][0] - expected_at_11) < 1e-6
    release=Path(tempfile.mkdtemp(prefix=".layer-panel-release-",dir=opts.screenshot.resolve().parent))
    assert not release.is_relative_to(Path(tmp).resolve())
    call("project_action", action="new", name="layer-panel-finished", folder=str(release))
    wait_editor_idle()
    wait_for(lambda: Path(call("get_app_state")["project_folder"]).resolve()==release.resolve()
             and not call("get_asset_diagnostics")["project_loading"],"native layer panel released owned temporary project")
assert not Path(tmp).exists(),tmp
print("native animation layer panel physical controls, history, persistence and reset passed")
assert unchanged,"untouched fit-end field retained an obsolete endpoint after tempo changed"
print("native untouched layer endpoint follows tempo, preserving explicit draft and history",flush=True)
