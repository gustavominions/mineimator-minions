import argparse
import base64
import copy
import hashlib
import json
import math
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

def marker(frame):
    call("set_playback", marker=frame, playing=False)

def snapshot(ids):
    poses = []
    for i in range(0, len(ids), 32):
        batch = ids[i:i+32]
        result = call("get_timelines", save_ids=batch, include_keyframes=False, include_children=False)
        assert result["count"] == len(batch)
        assert [t["save_id"] for t in result["timelines"]] == batch
        poses.extend(result["timelines"])
    return poses

def render(camera, frame):
    reply = call("render_camera_frame", raw=True, camera_save_id=camera, frame=frame,
        renderer="realistic", width=320, height=180, samples=1, profile=True)
    png = base64.b64decode(reply["content"][1]["data"], validate=True)
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    assert int.from_bytes(png[16:20], "big") == 320 and int.from_bytes(png[20:24], "big") == 180
    timing = json.loads(reply["content"][0]["text"])["timing_ms"]
    assert timing["animate"] > 0 and timing["total"] >= timing["animate"]
    return hashlib.sha256(png).hexdigest(), timing

def validate(name, camera, ids, cube, limb):
    reports = []
    reference = {}
    for run in range(2):
        marker(0)
        render(camera, 0)
        times = []
        for frame in (1, 3, 5, 7, 9, 10, 6, 2):
            marker(frame)
            pose = snapshot(ids)
            image, timing = render(camera, frame)
            assert snapshot(ids) == pose, "render did not restore native timeline pose"
            digest = hashlib.sha256(json.dumps(pose, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
            key = (digest, image)
            if frame in reference:
                assert reference[frame] == key, (name, run, frame, key, reference[frame])
            else:
                reference[frame] = key
            if expected:
                assert expected[name]["timelines"] == len(ids)
                assert expected[name]["frames"][str(frame)] == image, (name, frame, image, expected[name]["frames"][str(frame)])
            sampled = next(t for t in pose if t["save_id"] == cube)
            assert math.isclose(sampled["values"].get("POS_X", 0),min(5,-2+1.2*frame),abs_tol=1e-7), sampled
            bent = next(t for t in pose if t["save_id"] == limb)
            assert math.isclose(bent["values"]["BEND_ANGLE_X"],5+3*frame,abs_tol=1e-7), bent
            times.append({"frame": frame, **timing, "pose_sha256": digest, "png_sha256": image})
        reports.append({"run": run, "samples": times,
                        "animate_median_ms": statistics.median(t["animate"] for t in times),
                        "total_median_ms": statistics.median(t["total"] for t in times)})
    assert len({v[0] for v in reference.values()}) > 1 and len({v[1] for v in reference.values()}) > 1
    print(json.dumps({"workload": name, "timelines": len(ids), "frames": len(reference),
                      "reports": reports}, sort_keys=True), flush=True)

def replace_ids(value, mapping):
    if isinstance(value, str):
        return mapping.get(value, value)
    if isinstance(value, list):
        return [replace_ids(x, mapping) for x in value]
    if isinstance(value, dict):
        return {k: replace_ids(x, mapping) for k,x in value.items()}
    return value

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="native-animate-abba-") as tmp:
    root = Path(tmp)
    scene = root / "scene"
    call("project_action", action="new", name="animate", folder=str(scene))
    call("set_environment", sky_clouds_show=False, ground_show=False)
    camera = call("create_object", type="camera", name="camera")["save_id"]
    anchor = call("create_object", type="folder", name="anchor",
                  values={"POS_X": 0, "POS_Y": 30, "POS_Z": 50})["save_id"]
    group = call("create_object", type="folder", name="group")["save_id"]
    cube = call("create_object", type="cube", name="cube", parent_save_id=group)["save_id"]
    for frame, x, y, z, rot, scale, rgb in ((0, -2, 0, 9, 0, .3, "#CF6050"),
                                          (10, 10, 2, 12, 30, .5, "#40B0E0")):
        call("set_timeline_values", save_id=group, frame=frame,
             values={"POS_X": x/2, "POS_Y": y, "ROT_Z": rot/3, "TRANSITION": "linear"})
        call("set_timeline_values", save_id=cube, frame=frame,
             values={"POS_X": x, "POS_Y": y, "POS_Z": z, "ROT_X": rot, "ROT_Y": rot/2, "ROT_Z": rot/3,
                     "SCA_X": scale, "SCA_Y": scale, "SCA_Z": scale, "RGB_MUL": rgb,
                     "ALPHA": 0.8 if frame else 1, "ROUGHNESS": .25 if frame else .65,
                     "TRANSITION": "linear"})
        call("set_timeline_values", save_id=anchor, frame=frame,
             values={"POS_X": 20+x, "TRANSITION": "linear"})
    marker(0)
    look = call("configure_look_at", save_id=cube, target_save_id=anchor, frame=0, blend=.5)["modifier_save_id"]
    limit = call("add_modifier", save_id=cube, modifier="limit_pos", values={
        "LIMIT_POS_MAX_ENABLED_X": True, "LIMIT_POS_MAX_X": 5})["modifier_save_id"]
    assert look and limit
    before = {t["save_id"] for t in call("list_timelines")["timelines"]}
    character = call("create_object", type="character", name="bend control",
                     values={"POS_X": -24, "SCA_X": .6, "SCA_Y": .6, "SCA_Z": .6})["save_id"]
    parts = [t["save_id"] for t in call("list_timelines")["timelines"]
             if t["save_id"] not in before and t["save_id"] != character]
    limb = next(sid for sid in parts if call("configure_ik", save_id=sid)["ik_supported"])
    for frame, angle in ((0, 5), (10, 35)):
        call("set_timeline_values", save_id=limb, frame=frame, values={"BEND_ANGLE_X": angle,
             "BEND_ANGLE_Y": angle/2, "BEND_ANGLE_Z": angle/3, "TRANSITION": "linear"})
    call("camera_look_at", save_id=camera, pos=[0,-120,42], target=[0,0,10])
    marker(0)
    seed = Path(call("project_action", action="save")["path"])
    original = seed.read_bytes()
    doc = json.loads(original)
    records = {t["id"]:t for t in doc["timelines"]}
    assert records[cube]["parent"] == group
    assert records[look]["parent"] == cube and records[limit]["parent"] == cube
    assert anchor in json.dumps(records[look]["keyframes"])
    assert call("get_timeline", save_id=cube)["animated"]
    assert records[limb]["keyframes"]["10"]["BEND_ANGLE_X"] == 35
    ids = [t["id"] for t in doc["timelines"]]
    validate("small constrained hierarchy", camera, ids, cube, limb)

    if expected:
        # Seed has actual native keyframes and modifiers; clone its complete authored subtree.
        dense = copy.deepcopy(doc)
        ids = [t["id"] for t in dense["timelines"]]
        root_parent = records[group]["parent"]
        first_index = max(t["parent_tree_index"] for t in records.values() if t["parent"] == root_parent) + 1
        for i in range(255):
            mapping = {sid: f"{kind}{i:015X}" for sid,kind in ((group,"G"),(cube,"C"),(look,"L"),(limit,"M"))}
            assert all(sid not in ids for sid in mapping.values())
            for sid in (group,cube,look,limit):
                record = replace_ids(copy.deepcopy(records[sid]), mapping)
                record["name"] = f"{record['name']} {i}"
                if sid == group:
                    record["parent_tree_index"] = first_index + i
                    for values in record["keyframes"].values():
                        values["POS_X"] = values.get("POS_X", 0) + ((i % 16)-7.5)*18
                        values["POS_Y"] = values.get("POS_Y", 0) + (i//16+1)*18
                dense["timelines"].append(record)
                ids.append(record["id"])
        large = scene / "dense.miproject"
        large.write_text(json.dumps(dense, ensure_ascii=False), encoding="utf-8")
        assert call("project_action", action="open", path=str(large))["loaded"]
        deadline = time.monotonic()+30
        while not call("get_app_state")["assets_ready"]:
            assert time.monotonic() < deadline
            time.sleep(.05)
        assert call("get_app_state")["timeline_count"] == len(ids)
        call("camera_look_at", save_id=camera, pos=[0,-420,260], target=[0,135,10])
        marker(0)
        validate("256 visible animated cube hierarchies with limits and look-at", camera, ids, cube, limb)
        assert seed.read_bytes() == original
print("native animation constraints exact sampled poses, render restore and PNG passed", flush=True)
