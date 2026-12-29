import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import urllib.request

from Xlib import X, display, protocol

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--pid", type=int, required=True)
parser.add_argument("--mode", choices=("baseline-check", "retain-check"), required=True)
parser.add_argument("--reference", type=Path, required=True)
parser.add_argument("--log", type=Path, required=True)
opts = parser.parse_args()
assert os.environ.get("DISPLAY") and os.environ.get("XAUTHORITY")
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    body = {"jsonrpc": "2.0", "id": rid, "method": "tools/call",
            "params": {"name": name, "arguments": args}}
    req = urllib.request.Request(url, json.dumps(body).encode(), headers={
        "Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=30) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), result
    return result if raw else json.loads(result["content"][0]["text"])

def xdo(*args):
    return subprocess.run(["xdotool", *map(str, args)], check=True,
                          capture_output=True, text=True, timeout=10).stdout.strip()

def geometry(window):
    values = dict(l.split("=", 1) for l in xdo("getwindowgeometry", "--shell", window).splitlines())
    return int(values["WIDTH"]), int(values["HEIGHT"])

def window_for_editor():
    wins = xdo("search", "--onlyvisible", "--pid", opts.pid).split()
    candidates = [w for w in wins if "mine-imator" in xdo("getwindowname", w).lower()
                  and min(geometry(w)) >= 300]
    assert len(candidates) == 1, (wins, candidates)
    return candidates[0]

def log_records(prefix):
    with opts.log.open("rb") as stream:
        stream.seek(log_start)
        return [json.loads(line.split(prefix, 1)[1])
                for line in stream if prefix in line and line.endswith(b"\n")]

def snapshots():
    state = call("get_app_state")
    records = log_records(b"Native atlas lifecycle: ")
    assert records, "missing lifecycle observation"
    return state, records[-1]

def live_views(ownership):
    return {v["role"]: v for v in ownership["views"] if v["live"]}

def view_pools(ownership):
    live = live_views(ownership)
    pools = {}
    for role, v in live.items():
        found = [p for p in ownership["pools"] if p["owner"] == str(v["id"])
                 and p["width"] == v["width"] and p["height"] == v["height"]
                 and p["atlas"] >= 0 and p["atlas_eligible"]]
        if len(found) == 1:
            pools[role] = found[0]
    return pools

def wait_for(predicate, label):
    deadline = time.monotonic() + 30
    last = None
    while time.monotonic() < deadline:
        state, ownership = snapshots()
        last = ownership
        if predicate(ownership):
            assert state == scene_state, (label, state, scene_state)
            return ownership
        time.sleep(.1)
    raise AssertionError((label, last))

def native_hashes(ownership):
    result = {}
    for role, view in live_views(ownership).items():
        records = [h for h in log_records(b"Preview viewport hash: ")
                   if h["project"] == "native-atlas-lifecycle" and h["marker"] == 5
                   and h["view"] == role and (h["width"], h["height"]) == (view["width"], view["height"])]
        assert records, (role, view)
        h = records[-1]
        assert len(h["scene"]) == len(h["gizmo"]) == 64, h
        result[role] = [h["width"], h["height"], h["scene"], h["gizmo"]]
    return result

def preview(label, before):
    result = call("render_camera_frame", raw=True, camera_save_id=cam, renderer="standard",
                  width=320, height=180, frame=0, samples=2, profile=True)
    meta = json.loads(result["content"][0]["text"])
    stage = meta["pool_stage"]
    assert stage["mode"] == opts.mode and stage["success"], stage
    old = view_pools(before)
    current = view_pools(stage["before"])
    assert {role: p["atlas"] for role,p in old.items()} == {role: p["atlas"] for role,p in current.items()}, stage
    expected = {p["atlas"] for p in current.values()} if opts.mode == "retain-check" else set()
    assert set(stage["transferred"]) == expected, stage
    pools = stage["after"]["pools"]
    assert {p["atlas"] for p in pools} == expected and len(pools) == len(expected), stage
    assert all(p["surface_count"] == 1 and not p["gbuffers_ready"]
               and p["shadow_ready"] == p["shadow_cache"] == 0 and p["sample"] == -1 for p in pools), stage
    assert not ({p["id"] for p in pools} & {p["id"] for p in stage["before"]["pools"]}), stage
    png = base64.b64decode(result["content"][1]["data"], validate=True)
    assert struct.unpack(">II", png[16:24]) == (320, 180)
    observations[label] = {"native": native_hashes(before), "preview": hashlib.sha256(png).hexdigest()}
    assert call("get_app_state") == scene_state
    assert call("get_timeline", save_id=cube) == cube_state
    assert call("get_timeline", save_id=light) == light_state
    return stage

def atlas_ids(ownership):
    return {p["atlas"] for p in ownership["pools"] if p["atlas"] >= 0}

def toggle_secondary(window):
    xdo("windowfocus", "--sync", window)
    assert xdo("getwindowfocus") == window
    xdo("keydown", "F6")
    try:
        time.sleep(.08)
    finally:
        xdo("keyup", "F6")

def close_editor(window):
    d = display.Display()
    w = d.create_resource_object("window", int(window))
    atom = d.intern_atom("WM_PROTOCOLS")
    delete = d.intern_atom("WM_DELETE_WINDOW")
    assert delete in (w.get_wm_protocols() or []), "Qt window does not advertise WM_DELETE_WINDOW"
    msg = protocol.event.ClientMessage(window=w, client_type=atom,
                                       data=(32, [delete, X.CurrentTime, 0, 0, 0]))
    w.send_event(msg, event_mask=0, propagate=False)
    d.flush()
    d.close()
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        try:
            stat = Path(f"/proc/{opts.pid}/stat").read_text()
        except FileNotFoundError:
            return
        if stat.rsplit(")", 1)[1].split()[0] == "Z":
            return
        time.sleep(.1)
    raise AssertionError("native editor did not exit after WM_DELETE_WINDOW")

assert call("get_app_state")["assets_ready"]
log_start = opts.log.stat().st_size
observations = {}
with tempfile.TemporaryDirectory(prefix="minions-native-atlas-life-") as tmp:
    call("project_action", action="new", name="native-atlas-lifecycle", folder=tmp)
    cam = call("create_object", type="camera", name="camera")["save_id"]
    cube = call("create_object", type="cube", name="cube", values={"SCA_X": 3, "SCA_Y": 3, "SCA_Z": 3})["save_id"]
    light = call("create_object", type="point_light", name="point", values={
        "POS_X": 30, "POS_Y": -20, "POS_Z": 80, "LIGHT_RANGE": 240, "LIGHT_STRENGTH": 3})["save_id"]
    call("camera_look_at", save_id=cam, pos=[0, -230, 150], target=[0, 0, 0])
    call("set_environment", sky_time=0, sky_clouds_show=False, ground_show=False)
    call("set_render_settings", shadows=True)
    call("set_playback", marker=5, playing=False)
    call("select_timelines", save_ids=[])
    call("project_action", action="save")
    scene_state = call("get_app_state")
    cube_state = call("get_timeline", save_id=cube)
    light_state = call("get_timeline", save_id=light)
    window = window_for_editor()
    original = wait_for(lambda o: set(view_pools(o)) == {"main", "second"}, "initial dual atlas")
    first_stage = preview("initial", original)
    first = view_pools(first_stage["before"])
    old_width, old_height = geometry(window)
    assert old_width > 1000 and old_height > 600, (old_width, old_height)
    xdo("windowsize", "--sync", window, old_width - 96, old_height - 56)
    assert geometry(window) != (old_width, old_height)
    def resized(o):
        now = view_pools(o)
        return set(now) == {"main", "second"} and any(
            (p["width"], p["height"]) != (first[r]["width"], first[r]["height"])
            for r, p in now.items()) and all(
                first[r]["atlas"] not in atlas_ids(o)
                for r, p in now.items() if (p["width"], p["height"]) != (first[r]["width"], first[r]["height"]))
    second = wait_for(resized, "physical resize and old owner eviction")
    second_stage = preview("resized", second)
    changed = {first[r]["atlas"] for r,p in view_pools(second).items()
               if (p["width"], p["height"]) != (first[r]["width"], first[r]["height"])}
    assert changed and changed.isdisjoint(second_stage["prior_alive"]), second_stage
    old_second = view_pools(second_stage["before"])["second"]["atlas"]
    toggle_secondary(window)
    third = wait_for(lambda o: set(live_views(o)) == {"main"} and set(view_pools(o)) == {"main"}
                     and old_second not in atlas_ids(o), "F6 secondary close")
    third_stage = preview("closed", third)
    assert old_second not in third_stage["prior_alive"], third_stage
    toggle_secondary(window)
    fourth = wait_for(lambda o: set(view_pools(o)) == {"main","second"}
                      and old_second not in atlas_ids(o), "F6 secondary reopen")
    fourth_stage = preview("reopened", fourth)
    assert view_pools(fourth_stage["before"])["second"]["atlas"] != old_second
    assert call("get_app_state") == scene_state and not scene_state["project_changed"]
    assert len({v["preview"] for v in observations.values()}) == 1, observations
    if opts.mode == "baseline-check":
        opts.reference.write_text(json.dumps(observations, sort_keys=True))
    else:
        assert json.loads(opts.reference.read_text()) == observations, observations
    close_editor(window)
print("native atlas lifecycle: physical resize, F6 close/reopen, exact hashes, clean WM_DELETE_WINDOW")
