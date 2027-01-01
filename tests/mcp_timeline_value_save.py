import argparse
import base64
import hashlib
import json
from pathlib import Path
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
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

def save(path=None):
    saved = call("project_action", action="save")
    file = Path(saved["path"])
    assert saved["saved"] and file.is_file() and (path is None or file == path), saved
    return file, file.read_bytes()

def by_id(data):
    return {r["id"]: r for r in json.loads(data)["timelines"]}

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="native-timeline-value-save-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="timeline-values", folder=tmp)
    camera = call("create_object", type="camera", name="camera")["save_id"]
    cube = call("create_object", type="cube", name="static control")["save_id"]
    moving = call("create_object", type="cube", name="animated control", values={"POS_X": -35})["save_id"]
    text = call("create_object", type="text", name="caption", values={"POS_X": 15, "POS_Z": 12})["save_id"]
    call("set_timeline_values", save_id=moving, frame=0, values={"POS_Z": 8, "TRANSITION": "linear"})
    call("set_timeline_values", save_id=moving, frame=10, values={"POS_Z": 28})
    call("camera_look_at", save_id=camera, pos=[0,-160,75], target=[0,0,12])
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=0, playing=False)
    seed, seed_bytes = save()
    doc = json.loads(seed_bytes)
    caption = 'quoted "text" \\ å'
    for row in doc["timelines"]:
        if row["id"] == cube:
            row["animated"] = False
            row["keyframes"] = {}
            row["default_values"] = {"POS_X": 20, "POS_Z": 4, "SCA_X": .3, "SCA_Y": .3,
                                     "SCA_Z": .3, "RGB_MUL": "#6AA7DF", "ALPHA": .85}
            row["current_values"] = {"POS_Z": 6, "ROT_Z": 20, "ROUGHNESS": .55}
        elif row["id"] == text:
            row["animated"] = False
            row["keyframes"] = {}
            row["current_values"] = {"TEXT": caption, "POS_Z": 18, "RGB_MUL": "#A0C0D0"}
    path = root / "mixed.miproject"
    path.write_text(json.dumps(doc, ensure_ascii=False), encoding="utf-8")
    ids = [camera, cube, moving, text]
    open_scene(path, len(ids))
    before = snapshot(ids)
    assert before[cube]["animated"] is False and before[cube]["world_pos"] == [20,0,6]
    assert before[cube]["values"]["ROUGHNESS"] == .55 and before[cube]["values"]["ROT_Z"] == 20
    assert before[text]["values"]["TEXT"] == caption
    assert [k["frame"] for k in before[moving]["keyframes"]] == [0,10]
    _, original = save(path)
    rows = by_id(original)
    assert not rows[cube].get("animated", False) and rows[cube]["keyframes"] == {}
    assert rows[cube]["default_values"]["POS_X"] == 20 and rows[cube]["current_values"]["POS_Z"] == 6
    assert rows[cube]["current_values"]["ROT_Z"] == 20 and rows[cube]["current_values"]["ROUGHNESS"] == .55
    assert rows[moving]["keyframes"]["10"]["POS_Z"] == 28
    images = [render(camera, f) for f in (0,10)]
    assert images[0] != images[1]
    assert snapshot(ids) == before and save(path)[1] == original
    call("rename_timeline", save_id=cube, new_name="static renamed")
    changed = snapshot(ids)
    _, renamed = save(path)
    assert by_id(renamed)[cube]["name"] == "static renamed" and renamed != original
    assert call("history_action", action="undo")["ok"]
    assert snapshot(ids) == before and save(path)[1] == original
    assert call("history_action", action="redo")["ok"]
    assert snapshot(ids) == changed and save(path)[1] == renamed
    assert [render(camera, f) for f in (0,10)] == images
    open_scene(path, len(ids))
    assert snapshot(ids) == changed and [render(camera, f) for f in (0,10)] == images
    assert path.read_bytes() == renamed and seed.read_bytes() == seed_bytes
    assert by_id(save(path)[1]) == by_id(renamed)
print("native timeline default/current values exact save history and reopen passed", flush=True)
