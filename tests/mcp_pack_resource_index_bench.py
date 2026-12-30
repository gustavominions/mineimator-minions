import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import statistics
import struct
import tempfile
import time
import urllib.request
import zlib
import zipfile

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--mode", choices=("scan", "index"), required=True)
parser.add_argument("--resources", type=int, default=512)
parser.add_argument("--groups", type=int, default=3)
parser.add_argument("--output", required=True, type=Path)
opts = parser.parse_args()
assert 64 <= opts.resources <= 2048 and 2 <= opts.groups <= 10
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return result if raw else json.loads(result["content"][0]["text"])

def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)

def png(blue):
    pixels = b"".join(b"\0" + b"".join(bytes((x * 16, y * 16, blue, 255)) for x in range(16)) for y in range(16))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))

def pack(path, blue):
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta", json.dumps({"pack": {"pack_format": 5, "description": "texture index fixture"}}))
        archive.writestr("assets/minecraft/textures/block/stone.png", png(blue))

def ready(filenames, timeout=180):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = call("get_app_state")
        if state["assets_ready"] and not state["window_state"] and state["render_queue"]["editor_idle"]:
            entries = call("list_resources")["resources"]
            by_name = {entry["filename"]: entry for entry in entries if entry["filename"] in filenames}
            if set(by_name) == set(filenames) and all(entry["ready"] for entry in by_name.values()):
                return by_name
        time.sleep(0.25)
    raise AssertionError(("resource readiness", filenames))

def snapshot(custom_names=(), min_resources=None, *, idle=False):
    result = call("stage_pack_texture_snapshot")
    assert result["valid"], result
    builtin = [entry for entry in result["packs"] if entry["builtin"]]
    custom = [entry for entry in result["packs"] if not entry["builtin"]]
    assert len(builtin) == 1 and builtin[0]["filename"] == "", result
    assert sorted(entry["filename"] for entry in custom) == sorted(custom_names), result
    assert result["active_count"] == len(result["packs"]) == 1 + len(custom_names), result
    if min_resources is None:
        min_resources = opts.resources + 1 + len(custom_names)
    assert result["resource_count"] >= min_resources, result
    if idle:
        assert not custom_names and min_resources == 1 and result["resource_count"] == 1, result
    for entry in result["packs"]:
        assert entry["entries"] >= 0 and entry["pages"], result
        assert all(page["locations"] >= 0 and page["size"] > 0 and len(page["rgba_sha256"]) == 64 for page in entry["pages"]), result
        if not idle or entry["entries"] > 0:
            assert entry["entries"] > 0 and all(page["locations"] > 0 for page in entry["pages"]), result
    return result

def measure(camera, phase, active, resource_count, groups):
    expected = {}
    rows = []
    frames = [0, 10, 0, 10]
    call("set_playback", marker=5, playing=False)
    state = call("get_app_state")
    assert state["assets_ready"] and not state["window_state"] and not state["placing"], state
    assert state["timeline_marker"] == 5 and not state["timeline_playing"], state
    assert state["render_queue"]["state"] == "idle" and state["render_queue"]["jobs"] == [], state
    if not state["render_queue"]["editor_idle"]:
        initial = state
        expected_idle = copy.deepcopy(initial)
        expected_idle["render_queue"]["editor_idle"] = True
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            time.sleep(.1)
            state = call("get_app_state")
            if state["render_queue"]["editor_idle"]:
                assert state == expected_idle, (phase, "ready changed authored state", initial, state)
                break
            assert state == initial, (phase, "waiting changed authored state", initial, state)
        else:
            raise AssertionError((phase, "editor did not become idle", state))
    assert state["render_queue"]["editor_idle"]
    def require_state(where):
        actual = call("get_app_state")
        if actual != state:
            diff = {key: {"expected": state.get(key), "actual": actual.get(key)}
                    for key in sorted(set(state) | set(actual)) if key not in state or key not in actual or state[key] != actual[key]}
            print("PACK_INDEX_STATE_DIFF", phase, where, json.dumps(diff, sort_keys=True), flush=True)
            resources = call("list_resources")["resources"]
            print("PACK_INDEX_STATE_RESOURCES", len(resources),
                  [{"filename": r["filename"], "ready": r["ready"]} for r in resources if not r["ready"]],
                  flush=True)
        assert actual == state, (phase, where, state, actual)
    for renderer in ("quick", "standard", "realistic"):
        for group in range(groups + 1):
            records = []
            for frame in frames:
                require_state((renderer, group, frame, "before"))
                start = time.perf_counter()
                result = call("render_camera_frame", raw=True, renderer=renderer, camera_save_id=camera,
                              frame=frame, width=320, height=180, samples=2, profile=True)
                wall = (time.perf_counter() - start) * 1000
                meta = json.loads(result["content"][0]["text"])
                data = base64.b64decode(result["content"][1]["data"], validate=True)
                assert meta["frame"] == frame and data[:8] == b"\x89PNG\r\n\x1a\n"
                assert struct.unpack(">II", data[16:24]) == (320, 180)
                digest = hashlib.sha256(data).hexdigest()
                key = (renderer, frame)
                if key in expected:
                    assert expected[key] == digest, (phase, renderer, frame, expected[key], digest)
                else:
                    expected[key] = digest
                stats = meta["pack_texture"]
                for kind in ("add", "free"):
                    event = stats[kind]
                    assert event["active"] == event["calls"] * active, (phase, renderer, frame, event)
                    expected_scan = active if opts.mode == "index" else resource_count
                    assert event["scanned"] == event["calls"] * expected_scan, (phase, renderer, frame, event)
                records.append({"frame": frame, "png_sha256": digest, "pack_texture": stats,
                                "wall_ms": wall, "render_ms": meta["timing_ms"]["render"],
                                "preview_ms": meta["timing_ms"]["total"]})
                require_state((renderer, group, frame, "after"))
            assert records[0]["png_sha256"] == records[2]["png_sha256"]
            assert records[1]["png_sha256"] == records[3]["png_sha256"]
            assert records[0]["png_sha256"] != records[1]["png_sha256"], (phase, renderer, records)
            for kind in ("add", "free"):
                assert sum(row["pack_texture"][kind]["calls"] for row in records) > 0, (phase, renderer, kind)
            if group:
                rows.append({"phase": phase, "renderer": renderer, "group": group, "records": records})
                print("PACK_INDEX_GROUP", phase, renderer, group,
                      sum(r["pack_texture"]["add"]["scanned"] + r["pack_texture"]["free"]["scanned"] for r in records),
                      sum(r["pack_texture"]["add"]["cpu_ms"] + r["pack_texture"]["free"]["cpu_ms"] for r in records),
                      sum(r["render_ms"] for r in records), flush=True)
    return rows, expected

assert call("get_app_state")["assets_ready"]
initial_resources = call("list_resources")["resources"]
assert len(initial_resources) == 1 and initial_resources[0]["save_id"] == "minecraft" and initial_resources[0]["ready"]
initial = snapshot(min_resources=1, idle=True)
assert initial["resource_count"] == 1
with tempfile.TemporaryDirectory(prefix="minions-texture-index-") as tmp:
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="texture index benchmark", folder=str(project))
    camera = call("create_object", type="camera", name="texture-index camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[0, -260, 100], target=[0, 0, 30])
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False,
         sky_time=45, sky_color="#7090A0", twilight=False, brightness=1)
    for i in range(12):
        sid = call("create_object", type="text", name=f"animated text {i}", text=f"A{i:02d}",
                   values={"POS_X": (i % 4 - 1.5) * 35, "POS_Z": 18 + (i // 4) * 22,
                           "SCA_X": 0.5, "SCA_Y": 0.5, "SCA_Z": 0.5})["save_id"]
        call("set_timeline_values", save_id=sid, frame=0, values={"TEXT": f"A{i:02d}"})
        call("set_timeline_values", save_id=sid, frame=10, values={"TEXT": f"B{i:02d}"})
    call("create_object", type="block", name="pack stone", block_name="stone",
         values={"POS_Z": 0, "SCA_X": 2, "SCA_Y": 2, "SCA_Z": 1})
    seed = root / "texture-index-0000.png"
    seed.write_bytes(png(11))
    imported = call("import_asset", type="texture", path=str(seed))
    filenames = {imported["filename"]}
    cube = call("create_object", type="cube", name="resource cube",
                values={"POS_X": 70, "POS_Z": 8})["save_id"]
    call("bind_resource", save_id=cube, resource_save_id=imported["save_id"], slot="texture")
    call("set_playback", marker=5, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    path = Path(saved["path"])
    doc = json.loads(path.read_text(encoding="utf-8"))
    donor = next(entry for entry in doc["resources"] if entry["id"] == imported["save_id"])
    ids = {entry["id"] for entry in doc["resources"]}
    for i in range(1, opts.resources):
        entry = copy.deepcopy(donor)
        entry["id"] = f"texturebench{i:08d}"
        entry["filename"] = f"texture-index-{i:04d}.png"
        assert entry["id"] not in ids and entry["filename"] not in filenames
        ids.add(entry["id"])
        filenames.add(entry["filename"])
        (project / entry["filename"]).write_bytes(png(i % 256))
        doc["resources"].append(entry)
    path.write_text(json.dumps(doc, separators=(",", ":")), encoding="utf-8")
    no_pack_path = project / "no-pack.miproject"
    no_pack_path.write_bytes(path.read_bytes())
    assert call("project_action", action="open", path=str(path))["loaded"]
    ready(filenames)
    snapshots = {"initial_builtin": initial, "vanilla_before": snapshot()}
    rows, no_pack = measure(camera, "vanilla", snapshots["vanilla_before"]["active_count"],
                            snapshots["vanilla_before"]["resource_count"], opts.groups)
    snapshots["vanilla_after"] = snapshot()

    pack_names = ("texture-index-pack-a.zip", "texture-index-pack-b.zip")
    pack_ids = []
    for name, blue in zip(pack_names, (45, 220)):
        source = root / name
        pack(source, blue)
        loaded = call("import_asset", type="pack", path=str(source))
        assert loaded["filename"] == name, loaded
        pack_ids.append(loaded["save_id"])
        ready(filenames | set(pack_names[:len(pack_ids)]))
        snapshots[f"import_{len(pack_ids)}"] = snapshot(pack_names[:len(pack_ids)])
        assert (project / name).read_bytes() == source.read_bytes()
    assert call("project_action", action="save")["saved"]
    doc = json.loads(path.read_text(encoding="utf-8"))
    doc["project"]["pack"] = pack_ids[0]
    path.write_text(json.dumps(doc, separators=(",", ":")), encoding="utf-8")
    assert call("project_action", action="open", path=str(path))["loaded"]
    ready(filenames | set(pack_names))
    snapshots["two_pack_before"] = snapshot(pack_names)
    more, pack_a = measure(camera, "two_pack", snapshots["two_pack_before"]["active_count"],
                           snapshots["two_pack_before"]["resource_count"], opts.groups)
    rows.extend(more)
    snapshots["two_pack_after"] = snapshot(pack_names)
    assert any(pack_a[k] != no_pack[k] for k in no_pack if k[0] != "quick")

    assert call("stage_pack_texture_reload") == {"queued": True}
    ready(filenames | set(pack_names))
    snapshots["reload_pack_b"] = snapshot(pack_names)
    more, reloaded_a = measure(camera, "reloaded_pack_b", snapshots["reload_pack_b"]["active_count"],
                               snapshots["reload_pack_b"]["resource_count"], 1)
    rows.extend(more)
    assert reloaded_a == pack_a
    assert call("project_action", action="save")["saved"]
    doc = json.loads(path.read_text(encoding="utf-8"))
    pack_b_id = next(entry["id"] for entry in doc["resources"] if entry["filename"] == pack_names[1])
    doc["project"]["pack"] = pack_b_id
    path.write_text(json.dumps(doc, separators=(",", ":")), encoding="utf-8")
    assert call("project_action", action="open", path=str(path))["loaded"]
    ready(filenames | set(pack_names))
    snapshots["switch_pack_b"] = snapshot(pack_names)
    more, pack_b = measure(camera, "pack_b", snapshots["switch_pack_b"]["active_count"],
                           snapshots["switch_pack_b"]["resource_count"], 1)
    rows.extend(more)
    assert any(pack_b[k] != pack_a[k] for k in pack_a if k[0] != "quick")

    assert call("project_action", action="open", path=str(no_pack_path))["loaded"]
    ready(filenames)
    snapshots["reopen_vanilla"] = snapshot()
    more, final_no_pack = measure(camera, "reopen_vanilla", snapshots["reopen_vanilla"]["active_count"],
                                  snapshots["reopen_vanilla"]["resource_count"], 1)
    rows.extend(more)
    assert final_no_pack == no_pack
    state = call("project_action", action="new", name="texture index teardown")
    assert state["assets_ready"] and not state["window_state"]
    teardown = snapshot(min_resources=1, idle=True)
    resources = call("list_resources")["resources"]
    assert len(resources) == 1 and resources[0]["save_id"] == "minecraft" and resources[0]["ready"]
    assert teardown["resource_count"] == initial["resource_count"] == 1
    snapshots["teardown"] = teardown
    opts.output.write_text(json.dumps({"mode": opts.mode, "resources": opts.resources,
                                       "groups": opts.groups, "snapshots": snapshots, "rows": rows}), encoding="utf-8")
print("native texture index: exact registry, CPU atlas pixels/ownership, multiple pack reload/switch/reset, animated PNG and resource state")
