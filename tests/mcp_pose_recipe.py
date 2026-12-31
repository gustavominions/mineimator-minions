import argparse
import base64
import copy
import hashlib
import json
import uuid
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--reference-png")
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
        if label in ("balanced","deep","boundary32","boundary33"):
            size = {"boundary32":32,"boundary33":33}.get(label,256)
            pose = recipe(size, label != "balanced")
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
    cases = [("tiny", 1), ("shallow", 64), ("boundary32", 1), ("boundary33", 1),
             ("balanced", 16), ("deep", 16)]
    for label,count in cases:
        document = copy.deepcopy(seed)
        document["project"]["name"] = label
        expected = catalog(label, count, original)
        document["pose_library"] = expected
        source = folder / f"{label}.miproject"
        raw = json.dumps(document, ensure_ascii=True, separators=(",",":")).encode()
        source.write_bytes(raw)

        def measure(index):
            assert call("project_action",action="open",path=str(source))["loaded"]
            ready(source)
            target = folder / f"{label}-canonical-{index}.miproject"
            assert call("project_action",action="save",path=str(target))["saved"]
            persisted = target.read_bytes()
            assert json.loads(persisted)["pose_library"] == expected
            assert source.read_bytes() == raw
            assert call("capture_pose", save_id=model)["pose"] == original
            png = call("render_camera_frame", image=True, camera_save_id=camera, renderer="standard",
                       frame=0, width=192, height=128, samples=1)
            if opts.reference_png:
                assert png == opts.reference_png, (label,png,opts.reference_png)
            return persisted, png

        baseline = measure(0)
        assert measure(1) == baseline, label
        print(json.dumps({"workload":label,"parts":count*len(expected["poses"][0]["pose"]["parts"]),
                          "source_sha256":hashlib.sha256(raw).hexdigest(),
                          "persisted_sha256":hashlib.sha256(baseline[0]).hexdigest(),
                          "png_sha256":baseline[1]},sort_keys=True),flush=True)
        target = folder / f"{label}-canonical-1.miproject"
        assert call("project_action",action="open",path=str(target))["loaded"]
        ready(target)
        assert call("pose_library", action="get", pose_id=expected["poses"][0]["id"]) == expected["poses"][0]
        assert call("render_camera_frame",image=True,camera_save_id=camera,renderer="standard",
                    frame=0,width=192,height=128,samples=1) == baseline[1]
        print("native pose recipe exact saved catalog, source and PNG: " + label,flush=True)

    valid_path = target
    before_entry = expected["poses"][0]
    for size in (32,33,256):
        for kind in ("cycle", "unknown-parent"):
            invalid = copy.deepcopy(document)
            invalid["pose_library"]["poses"] = [copy.deepcopy(before_entry)]
            invalid["pose_library"]["poses"][0]["pose"] = recipe(size, True)
            parts = invalid["pose_library"]["poses"][0]["pose"]["parts"]
            parts["part000"]["parent"] = f"part{size-1:03}" if kind == "cycle" else "missing"
            broken = folder / f"{kind}-{size}.miproject"
            broken_raw = json.dumps(invalid).encode()
            broken.write_bytes(broken_raw)
            call("project_action",action="open",path=str(broken),error=True)
            ready(valid_path)
            assert call("pose_library",action="get",pose_id=before_entry["id"])==before_entry
            assert call("capture_pose",save_id=model)["pose"]==original
            assert broken.read_bytes()==broken_raw
            print(f"native pose recipe rejected {kind} at {size} parts without project mutation",flush=True)
print("native adaptive pose recipe exact catalog and cycle controls passed",flush=True)
