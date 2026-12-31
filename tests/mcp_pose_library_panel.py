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


parser = argparse.ArgumentParser(description="native pose library panel regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--editor-pid", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--screenshot", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(name, /, **args):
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
    return json.loads(result["content"][0]["text"])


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


    def move(window, x, y, *, client=False):
        hwnd = owned(window)
        focus(hwnd)
        ox, oy, width, height = bounds(hwnd)
        x, y = int(x), int(y)
        if client:
            x, y = x + ox, y + oy
        assert ox <= x < ox + width and oy <= y < oy + height, (x, y, ox, oy, width, height)
        assert user32.SetCursorPos(x, y)
        time.sleep(0.15)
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
        offset = opts.trace.stat().st_size
        move(window, x, y, client=True)
        trace(r"(POSE_LIBRARY_BUTTON_HOVER)", offset)
        offset = opts.trace.stat().st_size
        user32.mouse_event(2, 0, 0, 0, 0)
        try:
            trace(r"(POSE_LIBRARY_BUTTON_DOWN)", offset)
        finally:
            user32.mouse_event(4, 0, 0, 0, 0)
        trace(r"(POSE_LIBRARY_BUTTON_OPEN)", offset)


    def control(window, name, enabled=1):
        match = trace(r"POSE_LIBRARY_UI " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(\d+)",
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
        trace(r"(POSE_LIBRARY_BUTTON_HOVER)", offset)
        offset = opts.trace.stat().st_size
        command("mousedown", 1)
        try:
            trace(r"(POSE_LIBRARY_BUTTON_DOWN)", offset)
        finally:
            command("mouseup", 1)
        trace(r"(POSE_LIBRARY_BUTTON_OPEN)", offset)


    def control(window, name, enabled=1):
        match = trace(r"POSE_LIBRARY_UI " + re.escape(name) + r" wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(\d+)",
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
    parser.error("native pose library fixture requires Windows or Linux X11")


def accept_pose_file(window, path, save):
    path=path.resolve()
    set_text(window,"fileName",str(path) if sys.platform=="linux" else path.name)
    trace(r"POSE_LIBRARY_FILE_SELECTION wid=(\d+) path=([0-9a-f]+) enabled=(\d+) exists=(\d+)",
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
        trace(r"POSE_LIBRARY_FILE_ACCEPTED wid=(\d+) save=(\d+)",offset,
              accept=lambda row: int(row[0])==int(window) and row[1]==("1" if save else "0"))
        wait_for(lambda: not visible(window),"native pose file chooser closed")
    except AssertionError:
        if visible(window):
            try:
                capture(window,opts.screenshot.with_name("pose-file-chooser-failure.png"))
            except Exception:
                pass
        raise


def wait_editor_idle():
    offset = opts.trace.stat().st_size
    trace(r"(POSE_LIBRARY_ACTION_READY idle=1)", offset)


def library():
    return call("pose_library", action="list")["poses"]


def entry(pid):
    return call("pose_library", action="get", pose_id=pid)


def has_name(name):
    return next((item for item in library() if item["name"] == name), None)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-pose-library-panel-") as tmp:
    call("project_action", action="new", name="pose-panel", folder=tmp)
    wait_editor_idle()
    source = call("create_object", type="character", name="source")["save_id"]
    target = call("create_object", type="character", name="target")["save_id"]
    call("set_playback", marker=0, playing=False)
    original = call("capture_pose", save_id=source)["pose"]
    recipe = json.loads(json.dumps(original))
    part = next(iter(recipe["parts"]))
    recipe["parts"][part]["rotation"] = [12, 23, 34]
    call("apply_pose", save_id=source, pose=recipe, frame=0)
    call("set_playback", marker=0, playing=False)
    assert call("capture_pose", save_id=source)["pose"] == recipe
    call("select_timelines", save_ids=[source])
    wait_editor_idle()
    offset = opts.trace.stat().st_size
    main, x, y = trace(r"POSE_LIBRARY_BUTTON wid=(\d+) x=(\d+) y=(\d+)", offset)
    focus(main)
    click_toolbar(main, x, y)
    dialog, _, _, _ = trace(r"POSE_LIBRARY_UI capture wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(1)", offset)
    assert dialog != main
    focus(dialog)
    set_text(dialog, "name", "pose1")
    click_control(dialog, "capture")
    first = wait_for(lambda: has_name("pose1"), "real Capture pose widget")
    assert entry(first["id"])["pose"] == recipe
    set_text(dialog, "name", "pose2")
    click_control(dialog, "clone")
    cloned = wait_for(lambda: has_name("pose2"), "real Clone pose widget")
    assert cloned["id"] != first["id"] and entry(cloned["id"])["pose"] == recipe
    set_text(dialog, "name", "alt2")
    click_control(dialog, "rename")
    renamed = wait_for(lambda: has_name("alt2"), "real Rename pose widget")
    assert renamed["id"] == cloned["id"]
    click_control(dialog, "delete")
    wait_for(lambda: len(library()) == 1, "real Delete pose widget")
    call("history_action", action="undo")
    assert entry(cloned["id"])["name"] == "alt2"
    call("history_action", action="redo")
    assert len(library()) == 1

    expected_mirror = call("mirror_pose", save_id=source, pose=recipe)["pose"]
    set_text(dialog, "name", "mirror1")
    click_control(dialog, "mirror")
    mirrored = wait_for(lambda: has_name("mirror1"), "real Mirror clone widget")
    assert mirrored["id"] != first["id"] and entry(mirrored["id"])["pose"] == expected_mirror
    click_control(dialog, "delete")
    wait_for(lambda: len(library()) == 1, "real Delete mirrored pose widget")
    assert entry(first["id"])["pose"] == recipe

    offset=opts.trace.stat().st_size
    click_control(dialog,"exportFile")
    file_dialog,_,_,_=trace(r"POSE_LIBRARY_UI fileName wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(1)",offset)
    assert file_dialog!=dialog
    pose_file=Path(call("get_app_state")["project_folder"])/"poseasset.mipose"
    accept_pose_file(file_dialog,pose_file,True)
    wait_for(pose_file.is_file,"native saved pose file")
    file_bytes=pose_file.read_bytes()
    assert json.loads(file_bytes)=={"format":"mineimator-pose","version":1,"name":"pose1","pose":recipe}
    assert len(library())==1
    set_text(dialog,"name","importedpose")
    offset=opts.trace.stat().st_size
    click_control(dialog,"importFile")
    file_dialog,_,_,_=trace(r"POSE_LIBRARY_UI fileName wid=(\d+) x=(-?\d+) y=(-?\d+) enabled=(1)",offset)
    accept_pose_file(file_dialog,pose_file,False)
    imported=wait_for(lambda: has_name("importedpose"),"native imported pose")
    assert imported["id"]!=first["id"] and entry(imported["id"])["pose"]==recipe
    assert call("capture_pose",save_id=target)["pose"]==original and pose_file.read_bytes()==file_bytes
    call("history_action",action="undo")
    wait_for(lambda: len(library())==1,"native import undo")
    call("history_action",action="redo")
    wait_for(lambda: has_name("importedpose"),"native import redo")
    call("history_action",action="undo")
    wait_for(lambda: len(library())==1,"native imported pose removed")
    print("native pose library panel file save/load, recipe and undo passed",flush=True)

    state_pattern=r"POSE_LIBRARY_STATE target=(\S+) selected=(\S+) frame=([0-9a-f]*) grouped=(\d+) idle=(\d+)"
    apply_pattern=r"POSE_LIBRARY_APPLY target=(\S+) pose=(\S+) frame=(\d+) grouped=(\d+) ok=(\d+) undo_grouped=(\d+) error=([0-9a-f]*)"

    def apply_panel(pinned, pose_id, frame, grouped=False):
        offset=opts.trace.stat().st_size
        set_text(dialog,"frame",str(frame))
        trace(state_pattern,offset,lambda row: row==(pinned,pose_id,str(frame).encode().hex(),str(int(grouped)),"1"))
        offset=opts.trace.stat().st_size
        click_control(dialog,"apply")
        applied=trace(apply_pattern,offset)
        expected=(pinned,pose_id,str(frame),str(int(grouped)),"1",str(int(grouped)),"")
        assert applied==expected,applied

    def require_pose_keys(rig, frame, pose):
        parts=call("mirror_pose",save_id=rig,pose=pose)["part_save_ids"]
        assert set(parts)==set(pose["parts"])
        for name,sid in parts.items():
            rows=call("get_timeline",save_id=sid)["keyframes"]
            at_frame=[row for row in rows if row["frame"]==frame]
            assert len(at_frame)==1,(name,frame,rows)
            assert [at_frame[0]["values"].get("ROT_"+axis,0) for axis in "XYZ"]==pose["parts"][name]["rotation"],(name,at_frame)

    call("select_timelines", save_ids=[target])
    apply_panel(source,first["id"],10)
    call("set_playback", marker=10, playing=False)
    assert call("capture_pose", save_id=target)["pose"] == original, "dialog silently retargeted"
    assert call("capture_pose", save_id=source)["pose"] == recipe
    require_pose_keys(source,10,recipe)
    call("select_timelines", save_ids=[target])
    offset=opts.trace.stat().st_size
    click_control(dialog, "useSelection")
    trace(state_pattern,offset,lambda row: row==(target,first["id"],"3130","0","1"))
    apply_panel(target,first["id"],12)
    call("set_playback", marker=12, playing=False)
    assert call("capture_pose", save_id=target)["pose"] == recipe
    require_pose_keys(target,12,recipe)
    neutral_rig=call("create_object",type="character",name="neutral")["save_id"]
    assert call("capture_pose",save_id=neutral_rig)["pose"]==original
    neutral=call("pose_library",action="capture",save_id=neutral_rig,name="neutralgroup")
    offset=opts.trace.stat().st_size
    row=trace(r"POSE_LIBRARY_ROW "+re.escape(neutral["id"])+r" wid=(\d+) x=(-?\d+) y=(-?\d+)",offset)
    assert row[0]==str(dialog)
    state_pattern=r"POSE_LIBRARY_STATE target=(\S+) selected=(\S+) frame=([0-9a-f]*) grouped=(\d+) idle=(\d+)"
    offset=opts.trace.stat().st_size
    click(dialog,int(row[1]),int(row[2]))
    trace(state_pattern,offset,lambda row: row[0]==target and row[1]==neutral["id"] and row[3]=="0")
    offset=opts.trace.stat().st_size
    click_control(dialog,"grouped")
    trace(state_pattern,offset,lambda row: row[0]==target and row[1]==neutral["id"] and row[3]=="1")
    set_text(dialog,"frame","12")
    call("set_playback",marker=12,playing=False)
    call("select_timelines",save_ids=[neutral_rig])
    state=call("get_app_state")
    selection=state["selected_save_ids"]
    assert state["timeline_marker"]==12 and call("capture_pose",save_id=target)["pose"]==recipe
    offset=opts.trace.stat().st_size
    trace(state_pattern,offset,lambda row: row==(target,neutral["id"],"3132","1","1"))
    offset=opts.trace.stat().st_size
    click_control(dialog,"apply")
    applied=trace(r"POSE_LIBRARY_APPLY target=(\S+) pose=(\S+) frame=(\d+) grouped=(\d+) ok=(\d+) undo_grouped=(\d+) error=([0-9a-f]*)",offset)
    assert applied==(target,neutral["id"],"12","1","1","1",""),applied
    actual=call("capture_pose",save_id=target)["pose"]
    assert actual==original,(actual,original)
    assert call("get_app_state")["selected_save_ids"]==selection
    call("history_action",action="undo")
    assert call("capture_pose",save_id=target)["pose"]==recipe
    call("history_action",action="redo")
    assert call("capture_pose",save_id=target)["pose"]==original
    call("history_action",action="undo")
    assert call("capture_pose",save_id=target)["pose"]==recipe
    click_control(dialog,"grouped")
    call("pose_library",action="delete",pose_id=neutral["id"])
    print("native pose library panel one undo existing keys and selected target isolation passed",flush=True)
    capture(dialog, opts.screenshot)
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    wait_for(lambda: not visible(dialog), "pose dialog closed on project reset")
    assert entry(first["id"])["pose"] == recipe
    call("set_playback", marker=12, playing=False)
    assert call("capture_pose", save_id=target)["pose"] == recipe
    print("native pose library panel capture, clone, rename, delete, pinned target, apply and persistence passed")
