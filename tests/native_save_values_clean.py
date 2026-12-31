import argparse
import base64
import copy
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

def records(path):
    return {row["id"]: row for row in json.loads(path.read_bytes())["timelines"]}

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

REFERENCES = {
    "tiny mixed static and animated": [
        "7506c2310e0a766cc4332d0643c6a3c4b65326c9162c5454416298c9a5345534",
        "60845825cee52e000fa1e774ae33b9b39de957fc44b1466a45023861175e67e9"
    ],
    "4096 no-key cubes": [
        "6b55efe4b3c6fc5da1176fbcd1c45433c0501bd7b61825c87d03d024f94659eb"
    ],
    "1024 animated cubes": [
        "ee63b4804991e115750071f447ef4ab96e04aee4ae5327fd0c01a57e71c0804d",
        "4f10bc7f88a6f02b943f74042bb965290046edaa425b355873e1b713248099c4"
    ]
}

def save_exact(path):
    saved = call("project_action", action="save")
    assert saved["saved"] and Path(saved["path"]) == path, saved
    return path.read_bytes()

def verify(label, path, camera, control, ids, count, static_expected, frames):
    call("rename_timeline", save_id=control, new_name="native save control renamed")
    before = snapshot(ids)
    original = save_exact(path)
    saved_records = records(path)
    assert len(saved_records) == count
    assert sum(not r.get("animated", False) and not r.get("keyframes") for r in saved_records.values()) >= static_expected
    assert saved_records[control]["name"] == "native save control renamed"
    images = [render(camera, f) for f in frames]
    assert images == REFERENCES[label], (label, images, REFERENCES[label])
    for _ in range(3):
        assert save_exact(path) == original
        assert snapshot(ids) == before
        assert [render(camera, f) for f in frames] == images
        assert snapshot(ids) == before
        assert not call("get_app_state")["project_changed"]
    assert call("history_action", action="undo")["ok"]
    assert call("get_timeline", save_id=control)["name"] != "native save control renamed"
    assert call("history_action", action="redo")["ok"]
    assert snapshot(ids) == before
    assert save_exact(path) == original
    open_scene(path, count)
    assert snapshot(ids) == before
    assert [render(camera, f) for f in frames] == images
    assert path.read_bytes() == original
    print(json.dumps({"workload": label, "timelines": count, "static_expected": static_expected,
                      "sha256": hashlib.sha256(original).hexdigest(), "png": images}, sort_keys=True), flush=True)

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
    verify("tiny mixed static and animated", small, camera, cube, ids, len(ids), 2, (0, 10))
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
        verify(f"{count} " + ("animated" if animate else "no-key") + " cubes",
             path, camera, cube, controls, count+len(existing),
             2 if animate else count+2, (0,10) if animate else (0,))
print("clean native timeline value save matches five prior PNG references, exact bytes history and reopen", flush=True)
