import argparse
import base64
import hashlib
import json
import platform
from pathlib import Path
import statistics
import struct
import tempfile
import time
import urllib.request

from png_corner import png_corner


def digest(item, width=None, height=None):
    assert item["mimeType"] == "image/png"
    png = base64.b64decode(item["data"], validate=True)
    assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
    if width is not None:
        assert struct.unpack(">II", png[16:24]) == (width, height)
    return hashlib.sha256(png).hexdigest()


def measure(request, camera, renderer, frames, width, height, samples, batch, diagnostic=False):
    calls = [("render_camera_frame", dict(camera_save_id=camera, renderer=renderer,
              width=width, height=height, samples=samples, frame=frame, profile=True,
              **({"profile_scene": True} if diagnostic else {})))
             for frame in frames]
    start = time.perf_counter()
    client = []
    results = request(calls, batch, client_timing=client)
    wall = (time.perf_counter() - start) * 1000
    hashes = []
    stages = {}
    shadows = 0
    shadow_passes = []
    sky = []
    profiles = []
    images = []
    for frame, result in zip(frames, results):
        meta = json.loads(result["content"][0]["text"])
        assert meta["frame"] == frame
        hashes.append(digest(result["content"][1], width, height))
        sky.append(png_corner(base64.b64decode(result["content"][1]["data"])))
        if diagnostic:
            profiles.append(meta)
            images.append(result["content"][1]["data"])
        for name, value in meta["timing_ms"].items():
            stages[name] = stages.get(name, 0) + value
        shadows += meta.get("render_pass_ms", {}).get("shadows", 0)
        shadow_passes.append((meta.get("point_shadow_passes", 0), meta.get("point_multiview_passes", 0)))
    assert len(results) == len(frames)
    assert len(client) == (1 if batch else len(frames))
    server = stages["total"]
    http = {k: sum(x[k] for x in client) for k in client[0]}
    return {"wall_ms": wall, "preview_ms": server, "outside_preview_ms": wall - server,
            "headers_ms": http["headers_ms"], "outside_preview_headers_ms": http["headers_ms"] - server,
            "body_ms": http["body_ms"], "json_ms": http["json_ms"],
            "response_bytes": http["response_bytes"], "http_requests": len(client),
            "render_ms": stages["render"], "restore_ms": stages["restore"],
            "shadows_ms": shadows, "server_stages_ms": stages, "point_shadow_passes": shadow_passes,
            "png_sha256": hashes, "sky_rgba": sky, "profiles": profiles, "images": images}


def main():
    parser = argparse.ArgumentParser(description="compare single and batched render calls on a disposable editor")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    parser.add_argument("--revision", required=True)
    parser.add_argument("--graphics", required=True)
    parser.add_argument("--objects", type=int, choices=(8, 32, 128), default=32)
    parser.add_argument("--groups", type=int, default=5)
    parser.add_argument("--lights", type=int, choices=(0, 1, 4), default=0)
    parser.add_argument("--diagnostics-dir", type=Path)
    parser.add_argument("--expect-sky", action="store_true", help="assert opaque daytime sky corner")
    parser.add_argument("--renderers", nargs="+", choices=("quick", "standard", "realistic"),
                        default=("quick", "standard", "realistic"))
    parser.add_argument("--width", type=int, default=320)
    parser.add_argument("--height", type=int, default=180)
    parser.add_argument("--samples", type=int, default=2)
    opts = parser.parse_args()
    if not (1 <= opts.disposable_editor <= 65535 and 1 <= opts.groups <= 100
            and 64 <= opts.width <= 3840 and 64 <= opts.height <= 2160
            and 1 <= opts.samples <= 256):
        parser.error("invalid arguments")

    url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    rid = 0

    def request(calls, batch=False, client_timing=None):
        nonlocal rid
        payload = []
        for name, args in calls:
            rid += 1
            payload.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                            "params": {"name": name, "arguments": args}})

        def send(body):
            req = urllib.request.Request(url, json.dumps(body).encode(), headers={
                "Content-Type": "application/json", "Accept": "application/json",
            })
            start = time.perf_counter()
            with opener.open(req, timeout=180) as response:
                headers = time.perf_counter()
                data = response.read()
                body_done = time.perf_counter()
            reply = json.loads(data)
            if client_timing is not None:
                client_timing.append({"headers_ms": (headers - start) * 1000,
                    "body_ms": (body_done - headers) * 1000,
                    "json_ms": (time.perf_counter() - body_done) * 1000,
                    "response_bytes": len(data)})
            return reply

        replies = send(payload) if batch else [send(entry) for entry in payload]
        by_id = {reply["id"]: reply for reply in replies}
        assert len(by_id) == len(replies) == len(payload)
        results = []
        for entry in payload:
            reply = by_id[entry["id"]]
            assert "error" not in reply, reply
            result = reply["result"]
            assert not result.get("isError", False), result
            results.append(result)
        return results

    def call(name, /, **args):
        return json.loads(request([(name, args)])[0]["content"][0]["text"])

    def capture():
        return digest(request([("capture_viewport", {})])[0]["content"][0])

    assert call("get_app_state")["assets_ready"]
    with tempfile.TemporaryDirectory(prefix="minions-render-batch-") as tmp:
        call("project_action", action="new", name="render-batch", folder=tmp)
        camera = call("create_object", type="camera", name="bench camera")["save_id"]
        cube = None
        for i in range(opts.objects):
            sid = call("create_object", type="cube", name=f"cube {i}", values={
                "POS_X": ((i % 8) - 3.5) * 22, "POS_Y": (i // 8) * 22, "POS_Z": 8,
                "RGB_MUL": ("#C04040", "#4080C0", "#40A060")[i % 3],
            })["save_id"]
            if i == 0:
                cube = sid
        call("add_keyframe", save_id=cube, frame=0, values={"POS_Z": 8})
        call("add_keyframe", save_id=cube, frame=10, values={"POS_Z": 74})
        call("camera_look_at", save_id=camera, pos=[0, -270, 180],
             target=[0, (opts.objects - 1) // 8 * 11, 10])
        lights = []
        if opts.lights:
            call("set_environment", sunlight_strength=0, sunlight_color="#000000",
                 ambient_color="#404040", sky_time=90, sky_clouds_show=False, ground_show=False)
            for i in range(opts.lights):
                x, y = ((0, 20), (40, 60), (-40, 60), (0, -45))[i]
                lights.append(call("create_object", type="point_light", name=f"light {i}", values={
                    "POS_X": x, "POS_Y": y, "POS_Z": 62,
                    "LIGHT_RANGE": 280, "LIGHT_STRENGTH": 2, "LIGHT_COLOR": "#FFFFFF"})["save_id"])
            call("set_render_settings", shadows=True, samples=opts.samples)
        call("set_playback", marker=5)
        call("project_action", action="save")
        before = call("get_app_state")

        def timeline_states():
            return [json.loads(r["content"][0]["text"]) for r in request(
                [("get_timeline", {"save_id": sid}) for sid in [cube, *lights]], batch=True)]

        timelines_before = timeline_states()
        assert before["timeline_marker"] == 5
        frames = [0, 10, 10, 0]
        results = []
        for renderer in opts.renderers:
            runs = {"single": [], "batch": []}
            viewport_before = capture()
            expected_hashes = None
            for i in range(opts.groups + 1):
                modes = ("single", "batch") if i % 2 == 0 else ("batch", "single")
                pair = {}
                for mode in modes:
                    pair[mode] = measure(request, camera, renderer, frames, opts.width,
                                         opts.height, opts.samples, mode == "batch", opts.diagnostics_dir is not None)
                    assert call("get_app_state") == before
                    for after, original in zip(timeline_states(), timelines_before):
                        assert after["world_pos"] == original["world_pos"]
                        assert after["values"] == original["values"]
                    if opts.lights and renderer != "quick":
                        expected = opts.lights * (opts.samples if renderer == "realistic" else 1)
                        assert all((passes, multi) in ((expected * 6, 0), (expected, expected))
                                   for passes, multi in pair[mode]["point_shadow_passes"]), pair[mode]
                if opts.diagnostics_dir is not None:
                    failed = pair["single"]["png_sha256"] != pair["batch"]["png_sha256"]
                    failed |= opts.expect_sky and any(pixel != (129, 172, 255, 255)
                        for group in pair.values() for pixel in group["sky_rgba"])
                    if failed:
                        opts.diagnostics_dir.mkdir(parents=True, exist_ok=True)
                        for mode, group in pair.items():
                            for j, image in enumerate(group["images"]):
                                (opts.diagnostics_dir / f"{renderer}-{i}-{mode}-{j}.png").write_bytes(base64.b64decode(image))
                            (opts.diagnostics_dir / f"{renderer}-{i}-{mode}.json").write_text(json.dumps(
                                {k: v for k, v in group.items() if k != "images"}, indent=2))
                    for group in pair.values():
                        group.pop("images")
                        group.pop("profiles")
                if opts.expect_sky:
                    assert all(pixel == (129, 172, 255, 255)
                               for group in pair.values() for pixel in group["sky_rgba"]), pair
                assert pair["single"]["png_sha256"] == pair["batch"]["png_sha256"], pair
                a, b, c, d = pair["single"]["png_sha256"]
                assert a == d and b == c and a != b, pair
                assert pair["single"]["point_shadow_passes"] == pair["batch"]["point_shadow_passes"], pair
                if expected_hashes is None:
                    expected_hashes = pair["single"]["png_sha256"]
                assert pair["single"]["png_sha256"] == expected_hashes, pair
                if i:
                    for mode in modes:
                        runs[mode].append(pair[mode])
            results.append({
                "renderer": renderer, "frames": frames,
                "viewport_before_sha256": viewport_before, "viewport_after_sha256": capture(),
                "median_ms": {mode: {k: statistics.median(x[k] for x in samples)
                    for k in ("wall_ms", "preview_ms", "outside_preview_ms", "headers_ms",
                              "outside_preview_headers_ms", "body_ms", "json_ms", "render_ms",
                              "restore_ms", "shadows_ms", "http_requests", "response_bytes")}
                    for mode, samples in runs.items()},
                "runs": runs,
            })
    print(json.dumps({
        "timing": "four previews per group, sequential versus one JSON-RPC batch",
        "viewport_hashes": "informational only; whole UI may change between captures",
        "outside_preview_headers_ms": "request-to-headers minus preview timers; includes scheduling, response encoding and transport, not pure queue time",
        "system": platform.platform(), "revision": opts.revision, "graphics": opts.graphics,
        "objects": opts.objects, "lights": opts.lights, "width": opts.width, "height": opts.height,
        "samples": opts.samples, "groups": opts.groups, "results": results,
    }, indent=2))


if __name__ == "__main__":
    main()
