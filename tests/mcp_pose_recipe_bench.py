import argparse
import base64
import copy
import hashlib
import json
import statistics
import uuid
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--control", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(tool, *, image=False, error=False, **args):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": tool, "arguments": args}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (tool, args, result)
    if error:
        return result
    if image:
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II", png[16:24]) == (192, 128)
        return hashlib.sha256(png).hexdigest()
    return json.loads(result["content"][0]["text"])


def ready(path=None):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        state = call("get_app_state")
        actual = Path(state["project_file"]).resolve() if state["project_file"] else None
        if state["assets_ready"] and not state["window_state"] and (path is None or actual == path.resolve()):
            return state
        time.sleep(0.1)
    raise AssertionError("editor was not ready")


def row(offset, mode, op, valid):
    tail = opts.trace.read_bytes()[offset:].decode("utf-8", errors="replace")
    rows = [line.split() for line in tail.splitlines() if line.startswith("POSE_RECIPE ")]
    expected = [op, mode, f"valid={int(valid)}"]
    assert len(rows) == 1 and rows[0][1:4] == expected, (expected, rows)
    return int(rows[0][4].split("=")[1])


def timed(mode, op, *, valid=True, **args):
    opts.control.write_text(mode, encoding="ascii")
    offset = opts.trace.stat().st_size
    before = time.perf_counter_ns()
    result = call("project_action", action=op if valid else "open", error=not valid, **args)
    elapsed = time.perf_counter_ns() - before
    if valid:
        assert result["saved" if op == "save" else "loaded"], result
    decode = row(offset, mode, "load" if op == "open" else op, valid)
    return elapsed, decode


def recipe(size, chain):
    parts = {}
    for i in range(size):
        parent = "" if i == 0 else f"part{i-1:03}" if chain else f"part{(i-1)//2:03}"
        parts[f"part{i:03}"] = {"parent":parent, "rotation":[i%17, -i%13, i%7]}
    return {"version":1, "model":"custom-rig-fixture", "parts":parts}


def catalog(label, count, original):
    result = []
    for i in range(count):
        pose = copy.deepcopy(original)
        if label in ("balanced","deep"):
            pose = recipe(256, label == "deep")
        result.append({"id":str(uuid.uuid5(uuid.NAMESPACE_URL, f"mineimator-native-pose/{label}/{i}")),
                       "name":f"{label} {i}", "pose":pose})
    return {"version":1,"poses":result}


ready()
with tempfile.TemporaryDirectory(prefix="pose-recipe-") as directory:
    folder = Path(directory)
    call("project_action", action="new", name="pose-recipe-seed", folder=str(folder))
    call("set_playback", tempo=30, marker=0, playing=False)
    model = call("create_object", type="character", name="native rig")["save_id"]
    camera = call("create_object", type="camera", name="pose camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-100,-70,70], target=[0,0,16])
    call("set_environment", ground_show=False, sky_clouds_show=False)
    original = call("capture_pose", save_id=model)["pose"]
    assert original["parts"] and len(original["parts"]) <= 64, original
    native = call("pose_library", action="capture", save_id=model, name="native seed")
    assert native["pose"] == original
    path = Path(call("project_action", action="save")["path"])
    seed = json.loads(path.read_bytes())
    assert seed["format"] == 41 and seed["pose_library"]["poses"] == [native]
    cases = [("tiny", 1), ("shallow", 64), ("balanced", 16), ("deep", 16)]
    for label,count in cases:
        document = copy.deepcopy(seed)
        document["project"]["name"] = label
        expected = catalog(label, count, original)
        document["pose_library"] = expected
        source = folder / f"{label}.miproject"
        raw = json.dumps(document, ensure_ascii=True, separators=(",",":")).encode()
        source.write_bytes(raw)

        def measure(mode, index):
            open_wall, open_decode = timed(mode, "open", path=str(source))
            ready(source)
            target = folder / f"{label}-canonical-{index}.miproject"
            save_wall, save_decode = timed(mode, "save", path=str(target))
            persisted = target.read_bytes()
            assert json.loads(persisted)["pose_library"] == expected
            assert source.read_bytes() == raw
            assert call("capture_pose", save_id=model)["pose"] == original
            png = call("render_camera_frame", image=True, camera_save_id=camera, renderer="standard",
                       frame=0, width=192, height=128, samples=1)
            return persisted, png, {"open_wall_ns":open_wall,"open_decode_ns":open_decode,
                                    "save_wall_ns":save_wall,"save_decode_ns":save_decode}

        measure("A", "warm-a")
        measure("B", "warm-b")
        baseline = None
        rows = []
        for i,mode in enumerate("ABBAABBA"):
            persisted,png,stats = measure(mode,i)
            if baseline is None:
                baseline = (persisted,png)
            assert (persisted,png) == baseline, (label,mode,i)
            stats.update(mode=mode, workload=label, parts=count*len(expected["poses"][0]["pose"]["parts"]),
                         source_sha256=hashlib.sha256(raw).hexdigest(),
                         persisted_sha256=hashlib.sha256(persisted).hexdigest(), png_sha256=png)
            print("pose-recipe-run " + json.dumps(stats,sort_keys=True),flush=True)
            rows.append(stats)
        for mode in "AB":
            selected = [item for item in rows if item["mode"] == mode]
            summary = {key:statistics.median(item[key] for item in selected)
                       for key in ("open_wall_ns","open_decode_ns","save_wall_ns","save_decode_ns")}
            summary.update(mode=mode,workload=label)
            print("pose-recipe-summary " + json.dumps(summary,sort_keys=True),flush=True)
        target = folder / f"{label}-canonical-7.miproject"
        timed("B","open",path=str(target))
        ready(target)
        assert call("pose_library", action="get", pose_id=expected["poses"][0]["id"]) == expected["poses"][0]
        assert call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                    frame=0,width=192,height=128,samples=1) == baseline[1]
        print("native pose recipe exact saved catalog, source and PNG: " + label,flush=True)

    valid_path = target
    before_entry = expected["poses"][0]
    for kind in ("cycle", "unknown-parent"):
        invalid = copy.deepcopy(document)
        parts = invalid["pose_library"]["poses"][0]["pose"]["parts"]
        parts["part000"]["parent"] = "part255" if kind == "cycle" else "missing"
        broken = folder / (kind+".miproject")
        broken_raw = json.dumps(invalid).encode()
        broken.write_bytes(broken_raw)
        for mode in "AB":
            timed(mode, "open", path=str(broken), valid=False)
            ready(valid_path)
            assert call("pose_library",action="get",pose_id=before_entry["id"])==before_entry
            assert call("capture_pose",save_id=model)["pose"]==original
            assert broken.read_bytes()==broken_raw
        print("native pose recipe rejected " + kind + " in both modes without project mutation",flush=True)
print("native pose recipe ABBA exact and cycle controls passed",flush=True)
