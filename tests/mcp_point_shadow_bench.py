import argparse
import base64
import hashlib
import json
from pathlib import Path
import statistics
import struct
import tempfile
import time
import urllib.request


def main():
    parser = argparse.ArgumentParser(description="compare point shadow paths in a disposable running editor")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    parser.add_argument("--mode", required=True, choices=("six-pass", "multiview"))
    parser.add_argument("--against", type=Path)
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--warmup", type=int, default=2)
    parser.add_argument("--lights", type=int, choices=(1, 2, 4), default=1)
    parser.add_argument("--objects", type=int, choices=(8, 32, 128), default=32)
    parser.add_argument("--output", type=Path)
    opts = parser.parse_args()
    if not (1 <= opts.repeats <= 100 and 0 <= opts.warmup <= 20 and 1 <= opts.disposable_editor <= 65535):
        parser.error("invalid repeat count, warmup or port")
    url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    rid = 0

    def call(name, /, *, raw=False, client_timing=None, **args):
        nonlocal rid
        rid += 1
        body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
            "params": {"name": name, "arguments": args}}).encode()
        req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
            "Accept": "application/json"})
        opened = time.perf_counter()
        with opener.open(req, timeout=180) as response:
            headers = time.perf_counter()
            payload = response.read()
            body_done = time.perf_counter()
        reply = json.loads(payload)
        if client_timing is not None:
            client_timing.update(headers_ms=(headers - opened) * 1000,
                body_ms=(body_done - headers) * 1000,
                json_ms=(time.perf_counter() - body_done) * 1000,
                response_bytes=len(payload))
        assert reply["id"] == rid and "error" not in reply, reply
        result = reply["result"]
        assert not result.get("isError", False), (name, result)
        return result if raw else json.loads(result["content"][0]["text"])

    assert call("get_app_state")["assets_ready"]
    width, height = 320, 180
    with tempfile.TemporaryDirectory(prefix="minions-points-") as tmp:
        call("project_action", action="new", name="point-shadow-bench", folder=tmp)
        camera = call("create_object", type="camera", name="camera")["save_id"]
        call("camera_look_at", save_id=camera, pos=[190, -250, 180], target=[0, 0, 42])
        call("set_environment", sunlight_strength=0, sunlight_color="#000000",
             ambient_color="#404040", sky_time=90, sky_clouds_show=False, ground_show=False)
        call("create_object", type="cube", name="floor", values={
            "POS_Z": -12, "SCA_X": 12, "SCA_Y": 12, "SCA_Z": .5, "RGB_MUL": "#A0A0A0"})
        for j in range(opts.lights):
            xy = ((0, 0), (40, 20), (-40, 20), (0, -45))[j]
            call("create_object", type="point_light", name=f"light {j}", values={
                "POS_X": xy[0], "POS_Y": xy[1], "POS_Z": 62,
                "LIGHT_RANGE": 280, "LIGHT_STRENGTH": 2, "LIGHT_COLOR": "#FFFFFF"})
        positions = [(42, 0, 54), (-42, 0, 54), (0, 42, 54), (0, -42, 54),
                     (12, 0, 100), (-12, 0, 28), (34, 34, 28), (-34, -34, 28)]
        for i in range(opts.objects):
            x, y, z = positions[i % len(positions)]
            offset = (i // len(positions)) * 13
            call("create_object", type="cube", name=f"occluder {i}", values={
                "POS_X": x + offset, "POS_Y": y - offset, "POS_Z": z,
                "RGB_MUL": ("#A85F4C", "#4986C2", "#8FA348")[i % 3]})
        call("set_playback", marker=0)
        call("set_render_settings", shadows=True, samples=2)
        call("project_action", action="save")
        state = call("get_app_state")
        reports = {}
        for renderer in ("standard", "realistic"):
            samples, hashes = [], []
            for rep in range(opts.warmup + opts.repeats):
                start = time.perf_counter()
                client = {}
                result = call("render_camera_frame", raw=True, client_timing=client, profile=True, frame=0,
                    camera_save_id=camera, renderer=renderer, samples=2, width=width, height=height)
                elapsed = (time.perf_counter() - start) * 1000
                meta = json.loads(result["content"][0]["text"])
                passes = meta["point_shadow_passes"]
                multiview = meta["point_multiview_passes"]
                expected = opts.lights * (1 if renderer == "standard" else 2)
                assert passes == expected * (6 if opts.mode == "six-pass" else 1), meta
                if opts.mode == "six-pass":
                    assert multiview == 0 and passes % 6 == 0, meta
                else:
                    assert passes == multiview, meta
                png = base64.b64decode(result["content"][1]["data"], validate=True)
                assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
                assert struct.unpack(">II", png[16:24]) == (width, height)
                if rep >= opts.warmup:
                    hashes.append(hashlib.sha256(png).hexdigest())
                    timing = meta["timing_ms"]
                    assert 0 <= timing["total"] <= elapsed + 1, timing
                    samples.append({"wall_ms": elapsed, "render_ms": timing["render"],
                        "server_total_ms": timing["total"], "restore_ms": timing["restore"],
                        "outside_server_ms": elapsed - timing["total"],
                        "shadows_ms": meta["render_pass_ms"]["shadows"],
                        "point_shadow_passes": passes, "point_multiview_passes": multiview,
                        **client})
                assert call("get_app_state") == state
            assert len(set(hashes)) == 1, hashes
            if opts.output:
                opts.output.mkdir(parents=True, exist_ok=True)
                (opts.output / f"{opts.mode}-{renderer}.png").write_bytes(png)
            reports[renderer] = {"png_sha256": hashes[0],
                "median": {k: statistics.median(s[k] for s in samples) for k in samples[0]},
                "samples": samples}
    report = {"mode": opts.mode, "objects": opts.objects, "lights": opts.lights,
              "width": width, "height": height, "reports": reports}
    if opts.against:
        baseline = json.loads(opts.against.read_text())
        assert baseline["mode"] != opts.mode
        assert all(baseline[k] == report[k] for k in ("objects", "lights", "width", "height"))
        parity = {}
        for renderer, result in reports.items():
            old = baseline["reports"][renderer]
            six = result if opts.mode == "six-pass" else old
            multi = result if opts.mode == "multiview" else old
            parity[renderer] = {"png_exact": result["png_sha256"] == old["png_sha256"],
                "six_to_one": six["median"]["point_shadow_passes"] == 6 * multi["median"]["point_shadow_passes"],
                "shadow_speedup": six["median"]["shadows_ms"] / multi["median"]["shadows_ms"]}
        report["comparison"] = parity
        print(json.dumps(report, indent=2))
        assert all(v["png_exact"] and v["six_to_one"] for v in parity.values()), parity
    else:
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
