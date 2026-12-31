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
parser.add_argument("--reference", type=Path)
opts = parser.parse_args()
expected = json.loads(opts.reference.read_text(encoding="utf-8")) if opts.reference else None
observed = {}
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

def render(camera, frame, renderer, width, height):
    started = time.perf_counter()
    reply = call("render_camera_frame", raw=True, camera_save_id=camera, frame=frame, renderer=renderer,
                 width=width, height=height, samples=1, profile=True, remove_background=True)
    elapsed = (time.perf_counter() - started) * 1000
    png = base64.b64decode(reply["content"][1]["data"], validate=True)
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    assert int.from_bytes(png[16:20], "big") == width and int.from_bytes(png[20:24], "big") == height
    meta = json.loads(reply["content"][0]["text"])
    assert meta["timing_ms"]["render"] > 0
    return {"frame": frame, "render_ms": meta["timing_ms"]["render"], "total_ms": meta["timing_ms"]["total"],
            "wall_ms": elapsed, "pass_ms": meta.get("render_pass_ms", {}),
            "png_sha256": hashlib.sha256(png).hexdigest()}

def validate(label, camera, renderer, width, height, frames):
    key = f"{label}:{renderer}:{width}x{height}"
    reference = {}
    reports = []
    for run in range(2):
        render(camera, 0, renderer, width, height)
        samples = []
        for frame in frames:
            sample = render(camera, frame, renderer, width, height)
            digest = sample["png_sha256"]
            if str(frame) in reference:
                assert digest == reference[str(frame)], (label, renderer, run, frame, digest, reference[str(frame)])
            else:
                reference[str(frame)] = digest
            if expected is not None:
                assert digest == expected[key][str(frame)], (key, frame, digest, expected[key][str(frame)])
            samples.append(sample)
        reports.append({"run": run, "samples": samples,
            "render_median_ms": statistics.median(s["render_ms"] for s in samples),
            "total_median_ms": statistics.median(s["total_ms"] for s in samples),
            "wall_median_ms": statistics.median(s["wall_ms"] for s in samples)})
    if renderer != "quick":
        assert reference["0"] != reference["10"], (label, renderer, reference)
    if expected is not None:
        assert reference == expected[key]
    observed[key] = reference
    print(json.dumps({"workload":label, "renderer":renderer, "width":width, "height":height,
                      "reports":reports}, sort_keys=True), flush=True)

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="native-palette-abba-") as tmp:
    scene = Path(tmp) / "scene"
    call("project_action", action="new", name="block-palette", folder=str(scene))
    call("set_environment", ground_show=False, sky_clouds_show=False, wind=False, sky_time=50)
    camera = call("create_object", type="camera", name="camera")["save_id"]
    environment = call("create_object", type="environment", name="palette controls")["save_id"]
    for frame, grass, foliage, oak in ((0,"#24A044","#35B050","#30A040"), (10,"#D03824","#B04020","#CF5025")):
        call("set_timeline_values", save_id=environment, frame=frame, values={
             "ENV_BIOME":"custom", "ENV_GRASS_COLOR":grass,
             "ENV_FOLIAGE_COLOR":foliage, "ENV_LEAVES_OAK_COLOR":oak,
             "ENV_GROUND_SHOW":False, "ENV_SKY_CLOUDS_SHOW":False, "ENV_WIND":False,
             "ENV_SKY_TIME":50, "TRANSITION":"linear"})
    seed_ids = []
    names = ("grass_block","oak_leaves","glass","stone")
    for i,name in enumerate(names):
        result = call("create_object", type="block", name=name, block_name=name,
                values={"POS_X":(i-1.5)*20,"POS_Y":0,"POS_Z":8})
        assert result["type"].lower()=="block", result
        seed_ids.append(result["save_id"])
        call("set_timeline_values", save_id=result["save_id"], frame=0,
             values={"POS_X":(i-1.5)*20,"POS_Y":0,"POS_Z":8})
    call("camera_look_at", save_id=camera, pos=[0,-110,70], target=[0,0,8])
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    seed = Path(saved["path"])
    original = seed.read_bytes()
    doc = json.loads(original)
    by_id = {t["id"]:t for t in doc["timelines"]}
    for sid,name in zip(seed_ids,names):
        assert by_id[sid]["block"]["name"] == name
    assert by_id[environment]["keyframes"]["0"]["ENV_BIOME"]=="custom"
    assert by_id[environment]["keyframes"]["0"]["ENV_GRASS_COLOR"] != by_id[environment]["keyframes"]["10"]["ENV_GRASS_COLOR"]
    # Small ordinary control and all three renderer variants.
    for renderer in ("quick","standard","realistic"):
        validate("four native block types",camera,renderer,320,180,(0,5,10,5))

    if expected and any(k.startswith("512 visible") for k in expected):
        dense=copy.deepcopy(doc)
        root_parent=by_id[seed_ids[0]]["parent"]
        first_index=max(t["parent_tree_index"] for t in by_id.values() if t["parent"]==root_parent)+1
        for i in range(508):
            source=seed_ids[i%len(seed_ids)]
            record=copy.deepcopy(by_id[source])
            sid=f"P{i:015X}"
            assert sid not in by_id
            record.update(id=sid,name=f"{names[i%len(names)]} {i}",parent_tree_index=first_index+i)
            for values in record["keyframes"].values():
                values["POS_X"]=((i%24)-11.5)*20
                values["POS_Y"]=(i//24+1)*20
                values["POS_Z"]=8
            dense["timelines"].append(record)
        large=scene/"dense.miproject"
        large.write_text(json.dumps(dense,ensure_ascii=False),encoding="utf-8")
        assert call("project_action",action="open",path=str(large))["loaded"]
        deadline=time.monotonic()+30
        while not call("get_app_state")["assets_ready"]:
            assert time.monotonic()<deadline
            time.sleep(.05)
        assert call("get_app_state")["timeline_count"]==len(dense["timelines"])
        call("camera_look_at",save_id=camera,pos=[0,-470,420],target=[0,210,8])
        call("set_playback",marker=0,playing=False)
        # Actual 512-block geometry with visible mixed materials and dynamic biome color.
        for renderer in ("standard","realistic"):
            validate("512 visible native blocks",camera,renderer,320,180,(0,5,10,5,0,10))
            validate("512 visible native blocks high resolution",camera,renderer,960,540,(0,10))
        assert seed.read_bytes()==original
    assert seed.read_bytes()==original
if expected is not None:
    assert observed == expected, (list(observed), list(expected))
print("PALETTE_REFERENCE "+json.dumps(observed,sort_keys=True),flush=True)
print("native block palette exact mixed materials and animated colors passed",flush=True)
