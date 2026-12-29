import argparse
import base64
import hashlib
import json
import math
import platform
import statistics
import struct
import tempfile
import urllib.request
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--revision", required=True)
parser.add_argument("--graphics", required=True)
opts = parser.parse_args()
assert 1 <= opts.disposable_editor <= 65535
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def batch(calls, raw=False):
    global rid
    payload = []
    for name, args in calls:
        rid += 1
        payload.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                        "params": {"name": name, "arguments": args}})
    body = payload if len(payload) != 1 else payload[0]
    req = urllib.request.Request(url, json.dumps(body).encode(), headers={
        "Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        replies = json.load(response)
    if len(payload) == 1:
        replies = [replies]
    by_id = {r["id"]: r for r in replies}
    assert len(by_id) == len(replies) == len(payload), replies
    results = []
    for p in payload:
        r = by_id[p["id"]]
        assert "error" not in r and not r["result"].get("isError", False), r
        results.append(r["result"] if raw else json.loads(r["result"]["content"][0]["text"]))
    return results

def call(name, /, **args):
    return batch([(name, args)])[0]

stage_keys = {"require", "clear", "color", "scene_mask", "geometry_mrt", "auxiliary",
              "cache_store", "cache_restore", "capture"}
draw_keys = {"color", "scene_mask", "geometry_mrt", "auxiliary"}

def render(camera, renderer, width, height, profile, state):
    result, app = batch([("render_camera_frame", {
        "camera_save_id": camera, "renderer": renderer, "width": width, "height": height,
        "samples": 2, "frame": 0, **({"profile": True} if profile else {})}),
        ("get_app_state", {})], raw=True)
    assert json.loads(app["content"][0]["text"]) == state
    meta = json.loads(result["content"][0]["text"])
    png = base64.b64decode(result["content"][1]["data"], validate=True)
    assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
    assert struct.unpack(">II", png[16:24]) == (width, height)
    digest = hashlib.sha256(png).hexdigest()
    if not profile:
        assert "gbuffer_breakdown_ms" not in meta and "gbuffer_world_profile" not in meta
        return digest
    parent = meta["render_pass_ms"]
    split = meta["gbuffer_breakdown_ms"]
    draws = meta["gbuffer_world_passes"]
    count = meta["gbuffer_calls"]
    hits = meta["gbuffer_cache_hits"]
    clears = meta["gbuffer_explicit_clears"]
    assert set(split) == stage_keys and set(draws) == draw_keys, meta
    assert all(math.isfinite(v) and v >= 0 for v in split.values())
    assert sum(split.values()) <= parent["gbuffers"] + 1e-6, meta
    assert 0 <= hits <= count and count > 0
    assert draws["color"] == count - hits and all(0 <= v <= count - hits for v in draws.values()), meta
    assert clears >= 5 * (count - hits), meta
    world = meta["gbuffer_world_profile"]
    assert set(world) == draw_keys
    for mode, item in world.items():
        assert 0 <= item["eligible"] <= item["scanned"]
        assert 0 <= item["replayed"] <= item["eligible"]
        assert 0 <= item["shape_texture_arrays"] <= item["eligible"] + item["replayed"]
        assert 0 <= item["timeline_ms"] <= item["list_ms"] <= item["world_ms"] <= split[mode] + 1e-6, meta
        assert 0 <= item["ground_ms"] + item["clouds_ms"] <= item["environment_ms"] + 1e-6, meta
        assert 0 <= item["cloud_pre_flush_ms"] + item["cloud_post_flush_ms"] <= item["clouds_ms"] + 1e-6, meta
        assert 0 <= item["environment_ms"] + item["list_ms"] <= item["world_ms"] + 1e-6, meta
        assert 0 <= item["reset_ms"] <= item["world_ms"] + 1e-6, meta
        if draws[mode]:
            assert item["lists"] > 0 and item["scanned"] > 0 and item["shape_texture_arrays"] > 0, meta
        else:
            assert all(v == 0 for v in item.values()), meta
    return {"gbuffer_world_profile": world, "png_sha256": digest, "render_ms": meta["timing_ms"]["render"],
            "gbuffer_ms": parent["gbuffers"], "gbuffer_breakdown_ms": split,
            "gbuffer_world_passes": draws, "gbuffer_calls": count, "gbuffer_cache_hits": hits,
            "gbuffer_explicit_clears": clears,
            "gbuffer_storage": meta["framebuffer_storage"]["gbuffers"]}

def measure(camera, renderer, width, height, state, objects, reports, condition):
    expected = render(camera, renderer, width, height, False, state)
    samples = [render(camera, renderer, width, height, True, state) for _ in range(9)]
    assert all(r["png_sha256"] == expected for r in samples)
    samples = samples[2:]
    counters = ("gbuffer_calls", "gbuffer_cache_hits", "gbuffer_explicit_clears",
                "render_ms", "gbuffer_ms")
    median = {k: statistics.median(s[k] for s in samples) for k in counters}
    for k in ("gbuffer_breakdown_ms", "gbuffer_world_passes", "gbuffer_storage"):
        median[k] = {f: statistics.median(s[k][f] for s in samples) for f in samples[0][k]}
    median["gbuffer_world_profile"] = {mode: {field: statistics.median(s["gbuffer_world_profile"][mode][field] for s in samples) for field in samples[0]["gbuffer_world_profile"][mode]} for mode in draw_keys}
    reports.append({"environment_condition": condition, "objects": objects, "width": width, "height": height, "renderer": renderer,
                    "png_sha256": expected, "median": median, "samples": samples})

assert call("get_app_state")["assets_ready"]
reports = []
with tempfile.TemporaryDirectory(prefix="minions-env-independent-") as tmp:
    call("project_action", action="new", name="env-independent", folder=str(Path(tmp) / "scene"))
    camera = call("create_object", type="camera", name="camera")["save_id"]
    for start in range(0, 32, 16):
        batch([("create_object", {"type": "cube", "name": f"cube {i}", "values": {
            "POS_X": ((i % 8) - 3.5) * 22, "POS_Y": (i // 8) * 22, "POS_Z": 8,
            "RGB_MUL": ("#C04040", "#4080C0", "#40A060")[i % 3]}})
            for i in range(start, start + 16)])
    call("camera_look_at", save_id=camera, pos=[0, -270, 180], target=[0, 33, 10])
    call("set_playback", marker=0, playing=False)
    conditions = ((True, True), (True, False), (False, True), (False, False))
    for renderer, order in (("standard", conditions), ("realistic", tuple(reversed(conditions)))):
        for ground, clouds in order:
            call("set_environment", ground_show=ground, sky_clouds_show=clouds)
            call("project_action", action="save")
            state = call("get_app_state")
            name = ("ground-on" if ground else "ground-off") + "/" + ("cloud-on" if clouds else "cloud-off")
            measure(camera, renderer, 960, 540, state, 32, reports, name)
            latest = reports[-1]
            for sample in latest["samples"]:
                entries = sample["gbuffer_world_profile"].values()
                for prefix, enabled in (("ground", ground), ("cloud", clouds)):
                    assert (sum(item[prefix + "_native_requests"] for item in entries) > 0) == enabled, latest
                    for item in entries:
                        requests, rejected = item[prefix + "_native_requests"], item[prefix + "_native_rejected"]
                        draws, triangles = item[prefix + "_native_draws"], item[prefix + "_native_triangles"]
                        assert 0 <= rejected <= requests <= item[prefix + "_draw_requests"], item
                        assert 0 <= draws <= requests - rejected, item
                        assert (draws > 0) == (triangles > 0), item
assert len(reports) == 8
print(json.dumps({"revision": opts.revision, "graphics": opts.graphics, "system": platform.platform(),
                  "timing": "CPU wall; software GL may defer work, not GPU time or FPS",
                  "samples_per_frame": 2, "warmup": 2, "repeats": 7, "results": reports}, indent=2))
