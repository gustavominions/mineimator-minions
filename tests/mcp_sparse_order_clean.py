import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(tool, *, image=False, **args):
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
    assert not result.get("isError"), (tool, args, result)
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


expected_stage_png = {
    "tiny": "99b23f9203b271b13979612e15c7349fb5ad6160070466b48ee57fcca1e5f114",
    "dense": "80129153fb8a09a289c014c6278b5a58d79508b3843db6c1064018108494c1af",
    "medium": "99b23f9203b271b13979612e15c7349fb5ad6160070466b48ee57fcca1e5f114",
    "wide_dense": "99b23f9203b271b13979612e15c7349fb5ad6160070466b48ee57fcca1e5f114",
    "sparse_boundary": "a917e986db3a810cfbedbe5f812225476e5e2ae5a1f7e499bd5a513340684f66",
    "long_sparse": "9bc442bb82eb2639dc3c5844090005c65e31294502f017ebd36b578dc227273b",
    "fractional_long": "99b23f9203b271b13979612e15c7349fb5ad6160070466b48ee57fcca1e5f114"
}

ready()
with tempfile.TemporaryDirectory(prefix="sparse-order-") as directory:
    folder = Path(directory)
    call("project_action", action="new", name="sparse-seed", folder=str(folder))
    call("set_playback", tempo=30, marker=0, playing=False)
    cube = call("create_object", type="cube", name="sparse cube")["save_id"]
    camera = call("create_object", type="camera", name="sparse camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-200,-200,180], target=[0,0,0])
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_timeline_values", save_id=cube, frame=0, values={"POS_X":0,"POS_Y":0,"POS_Z":0,"ROT_Z":0,"TRANSITION":"linear"})
    call("set_timeline_values", save_id=cube, frame=2, values={"POS_X":2,"POS_Y":1,"POS_Z":0,"ROT_Z":5,"TRANSITION":"linear"})
    seed = json.loads(Path(call("project_action", action="save")["path"]).read_bytes())
    prototype = next(row for row in seed["timelines"] if row["id"] == cube)
    rest = [row for row in seed["timelines"] if row["id"] != cube]
    assert prototype["animated"] and prototype["keyframes"]
    cases = [
        ("tiny", 1, [0,3,6], 3),
        ("dense", 32, list(range(64)), 31),
        ("medium", 48, [0,24,48,72,96,128,160,192,224,256,384,512], 192),
        ("wide_dense", 16, [i*32 for i in range(129)], 2048),
        ("sparse_boundary", 64, [0,1024,2048,4095], 2048),
        ("long_sparse", 96, [0,4000,12000,25000], 12000),
        ("fractional_long", 3, [0,1,12000,25000], 12000),
    ]
    for label,count,frames,sample in cases:
        doc = copy.deepcopy(seed)
        doc["project"]["name"] = label
        doc["timelines"] = copy.deepcopy(rest)
        authored_ids = []
        for i in range(count):
            row = copy.deepcopy(prototype)
            sid = f"SPARSE{i:010d}"
            authored_ids.append(sid)
            row["id"] = sid
            row["name"] = f"{label} {i}"
            row["parent_tree_index"] = i + len(rest)
            keys = {}
            for j,frame in enumerate(frames):
                values = copy.deepcopy(prototype["keyframes"]["0"])
                values.update({"POS_X":(i%12-6)*14+j*2, "POS_Y":(i//12-4)*14+j,
                               "POS_Z":0, "ROT_Z":j%36, "TRANSITION":"linear"})
                keys[str(frame)] = values
            if label == "fractional_long":
                keys["1.5"] = keys.pop("1")
            row["keyframes"] = keys
            doc["timelines"].append(row)
        path = folder / (label + ".miproject")
        original = json.dumps(doc, ensure_ascii=True, separators=(",",":")).encode()
        path.write_bytes(original)

        expected_bytes = None
        expected_png = None
        for r in range(2):
            assert call("project_action", action="open", path=str(path))["loaded"]
            ready(path)
            assert path.read_bytes() == original
            dest = folder / f"{label}-canonical-{r}.miproject"
            assert call("project_action", action="save", path=str(dest))["saved"]
            persisted = dest.read_bytes()
            saved = json.loads(persisted)
            saved_rows = {row["id"]: row for row in saved["timelines"]}
            assert all(sid in saved_rows for sid in authored_ids)
            for i,sid in enumerate(authored_ids):
                positions = [float(key) for key in saved_rows[sid]["keyframes"]]
                expected = [float(frame) for frame in frames]
                if label == "fractional_long":
                    expected[1] = 1.5
                assert positions == expected, (label,sid,positions,expected)
            png = call("render_camera_frame", image=True, camera_save_id=camera, renderer="standard",
                       frame=sample, width=192, height=128, samples=1)
            if expected_bytes is None:
                expected_bytes, expected_png = persisted, png
            assert persisted == expected_bytes and png == expected_png, (label,r,png,expected_png)
            assert png == expected_stage_png[label], (label,png,expected_stage_png[label])
            assert path.read_bytes() == original
        print(json.dumps({"workload":label,"source_sha256":hashlib.sha256(original).hexdigest(),
                          "persisted_sha256":hashlib.sha256(expected_bytes).hexdigest(),
                          "png_sha256":expected_png},sort_keys=True),flush=True)
        print("native clean sparse-order exact source, ordered keys, persisted bytes and stage PNG: " + label, flush=True)
print("native clean sparse order exact valid workloads passed", flush=True)
