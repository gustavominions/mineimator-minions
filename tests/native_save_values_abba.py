import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import statistics
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--flag", required=True, type=Path)
parser.add_argument("--log", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])

def mode(enabled):
    if enabled:
        opts.flag.write_text("candidate\n", encoding="ascii")
    else:
        opts.flag.unlink(missing_ok=True)

def records(path):
    return {row["id"]: row for row in json.loads(path.read_bytes())["timelines"]}

def samples():
    out = []
    for line in opts.log.read_text(encoding="utf-8", errors="replace").splitlines():
        if "NATIVE_SAVE_VALUES " in line:
            row = line.split("NATIVE_SAVE_VALUES ", 1)[1].split()
            if len(row) == 6:
                out.append(tuple(map(int, row)))
    return out

def render(camera, frame):
    reply = call("render_camera_frame", raw=True, camera_save_id=camera, frame=frame,
                 renderer="quick", width=320, height=180)
    png = base64.b64decode(reply["content"][1]["data"], validate=True)
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    assert int.from_bytes(png[16:20], "big") == 320 and int.from_bytes(png[20:24], "big") == 180
    return hashlib.sha256(png).hexdigest()

def snapshot(ids):
    state = {}
    for i in range(0, len(ids), 32):
        batch = ids[i:i+32]
        values = call("get_timelines", save_ids=batch, include_keyframes=True, include_children=False)
        assert values["count"] == len(batch)
        for row in values["timelines"]:
            item = {key: row[key] for key in ("name", "animated", "values", "world_pos", "parent_save_id") if key in row}
            item["keyframes"] = [{k:v for k,v in key.items() if k not in ("id", "selected")} for key in row.get("keyframes", [])]
            state[row["save_id"]] = item
    assert set(state) == set(ids)
    return state

def open_scene(path, count):
    assert call("project_action", action="open", path=str(path))["loaded"]
    deadline = time.monotonic() + 60
    while not call("get_app_state")["assets_ready"]:
        assert time.monotonic() < deadline
        time.sleep(.1)
    assert call("get_app_state")["timeline_count"] == count
    call("set_playback", marker=0, playing=False)

def save_sample(enabled, count, path):
    prev = len(samples())
    started = time.perf_counter()
    saved = call("project_action", action="save")
    wall_ms = (time.perf_counter() - started) * 1000
    assert saved["saved"] and Path(saved["path"]) == path, saved
    actual = samples()
    assert len(actual) == prev + 1, (prev, actual[-3:])
    m, defaults, currents, borrowed, value_ns, total_ns = actual[-1]
    assert m == int(enabled) and defaults == count, actual[-1]
    assert currents >= 1 and 0 < value_ns <= total_ns
    assert (borrowed > 0) if enabled else (borrowed == 0), actual[-1]
    return path.read_bytes(), {"mode": m, "default_calls": defaults, "current_calls": currents,
                               "borrowed_calls": borrowed, "values_ms": value_ns/1e6,
                               "total_ms": total_ns/1e6, "wall_ms": wall_ms}

def abba(label, path, camera, control, ids, count, static_expected, frames):
    mode(False)
    call("rename_timeline", save_id=control, new_name="native save control renamed")
    before = snapshot(ids)
    original, _ = save_sample(False, count, path)
    saved_records = records(path)
    assert sum(not r.get("animated", False) and not r.get("keyframes") for r in saved_records.values()) >= static_expected
    assert saved_records[control]["name"] == "native save control renamed"
    images = [render(camera, f) for f in frames]
    assert images
    if len(frames) > 1:
        assert len(set(images)) > 1, (label, images)
    phases = []
    for enabled in (False, True, True, False):
        mode(enabled)
        for _ in range(2):
            data, _ = save_sample(enabled, count, path)
            assert data == original, (label, enabled, "warm bytes")
        timing = []
        for _ in range(7):
            data, row = save_sample(enabled, count, path)
            assert data == original, (label, enabled, "timed bytes")
            timing.append(row)
        assert snapshot(ids) == before
        assert [render(camera, f) for f in frames] == images
        assert snapshot(ids) == before
        assert path.read_bytes() == original
        assert not call("get_app_state")["project_changed"]
        phases.append({"mode": int(enabled), "samples": timing,
                       **{k: statistics.median(t[k] for t in timing)
                          for k in ("values_ms", "total_ms", "wall_ms")}})
    for phase in phases:
        assert all(row["default_calls"] == count for row in phase["samples"])
    assert call("history_action", action="undo")["ok"]
    assert call("get_timeline", save_id=control)["name"] != "native save control renamed"
    assert call("history_action", action="redo")["ok"]
    assert snapshot(ids) == before
    data, _ = save_sample(False, count, path)
    assert data == original
    open_scene(path, count)
    assert [render(camera, f) for f in frames] == images
    after = snapshot(ids)
    assert after == before, (label, after, before)
    assert path.read_bytes() == original
    print(json.dumps({"workload": label, "timelines": count, "static_expected": static_expected,
                      "sha256": hashlib.sha256(original).hexdigest(), "png": images,
                      "phases": phases}, sort_keys=True), flush=True)

def clone(row, sid, name, tree_index, x, y, animated):
    row = copy.deepcopy(row)
    row["id"] = sid
    row["name"] = name
    row["parent_tree_index"] = tree_index
    row["animated"] = animated
    row["default_values"] = {"POS_X": x, "POS_Y": y, "POS_Z": 4,
                             "SCA_X": .3, "SCA_Y": .3, "SCA_Z": .3,
                             "RGB_MUL": "#6AA7DF", "ALPHA": .85}
    row["keyframes"] = {}
    if animated:
        row.pop("current_values", None)
        row["keyframes"] = {"0": {"POS_Z": 5, "ROT_Z": 10, "TRANSITION": "linear"},
                            "10": {"POS_Z": 13, "ROT_Z": 35, "RGB_MUL": "#D0804C", "ALPHA": .65}}
    else:
        row["current_values"] = {"POS_Z": 6, "ROT_Z": 20, "ROUGHNESS": .55}
    return row

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="native-save-values-") as tmp:
    root = Path(tmp)
    scene = root / "scene"
    call("project_action", action="new", name="save-values", folder=str(scene))
    camera = call("create_object", type="camera", name="camera")["save_id"]
    cube = call("create_object", type="cube", name="control")["save_id"]
    moving = call("create_object", type="cube", name="animated", values={"POS_X": -35})["save_id"]
    call("set_timeline_values", save_id=moving, frame=0, values={"POS_Z": 8, "TRANSITION": "linear"})
    call("set_timeline_values", save_id=moving, frame=10, values={"POS_Z": 28})
    text = call("create_object", type="text", name="caption", values={"POS_X": 15, "POS_Z": 12})["save_id"]
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("camera_look_at", save_id=camera, pos=[0,-160,75], target=[0,0,12])
    call("set_playback", marker=0, playing=False)
    mode(False)
    seed = Path(call("project_action", action="save")["path"])
    doc = json.loads(seed.read_bytes())
    rows = {r["id"]:r for r in doc["timelines"]}
    seed_row = rows[cube]
    # Native seed retains real template/parent references. The disposable file varies authored fields.
    for row in doc["timelines"]:
        if row["id"] == cube:
            row.update(clone(row, cube, "control", row["parent_tree_index"], 20, 0, False))
        elif row["id"] == text:
            row["animated"] = False
            row["keyframes"] = {}
            row["current_values"] = {"TEXT": 'quoted "text" \\ å', "POS_Z": 18, "RGB_MUL": "#A0C0D0"}
    ids = [r["id"] for r in doc["timelines"]]
    small = scene / "small.miproject"
    small.write_text(json.dumps(doc, ensure_ascii=False), encoding="utf-8")
    open_scene(small, len(ids))
    abba("tiny mixed static and animated", small, camera, cube, ids, len(ids), 2, (0, 10))
    # Build large scenes from same native seed, not thousands of RPC creations.
    original = copy.deepcopy(doc)
    root_parent = seed_row["parent"]
    first = max(r["parent_tree_index"] for r in original["timelines"] if r["parent"] == root_parent) + 1
    for count, animate in ((4096, False), (1024, True)):
        large = copy.deepcopy(original)
        existing = [r["id"] for r in large["timelines"]]
        for i in range(count):
            sid = f"{'A' if animate else 'S'}{i:015X}"
            assert sid not in existing
            side = 32 if animate else 64
            x = ((i%side)-(side-1)/2)*12
            y = (i//side+1)*12
            large["timelines"].append(clone(seed_row, sid, f"cube {i}", first+i, x, y, animate))
        path = scene / ("animated.miproject" if animate else "static.miproject")
        path.write_text(json.dumps(large, ensure_ascii=False), encoding="utf-8")
        open_scene(path, count+len(existing))
        call("camera_look_at", save_id=camera, pos=[0,-350,900], target=[0,side*6,12])
        call("set_playback", marker=0, playing=False)
        aimed = call("get_timeline", save_id=camera)["values"]
        canonical = {axis: float(f"{float(aimed.get(axis, 0)):.5f}") for axis in ("ROT_X", "ROT_Y", "ROT_Z")}
        call("set_timeline_values", save_id=camera, frame=0, values=canonical)
        authored = snapshot([camera])[camera]
        key = next(k for k in authored["keyframes"] if k["frame"] == 0)
        assert all(authored["values"].get(axis, 0) == v and key["values"].get(axis, 0) == v
                   for axis, v in canonical.items()), (canonical, authored)
        controls = existing + [large["timelines"][len(existing)+i]["id"] for i in (0, count//2, count-1)]
        abba(f"{count} " + ("animated" if animate else "no-key") + " cubes",
             path, camera, cube, controls, count+len(existing),
             2 if animate else count+2, (0,10) if animate else (0,))
mode(False)
print("native timeline value save exact bytes, history and PNG ABBA passed", flush=True)
