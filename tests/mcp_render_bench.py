import argparse
import base64
import hashlib
import json
import math
import platform
import statistics
import struct
import tempfile
import time
import urllib.request


def measure(call, camera, renderer, width, height, samples, repeats, warmup):
    times = []
    digests = []
    for i in range(warmup + repeats):
        start = time.perf_counter()
        result = call("render_camera_frame", raw=True, camera_save_id=camera,
                      renderer=renderer, width=width, height=height,
                      samples=samples, frame=0)
        elapsed = (time.perf_counter() - start) * 1000
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", png[16:24]) == (width, height)
        if i >= warmup:
            times.append(elapsed)
            digests.append(hashlib.sha256(png).hexdigest())
    ordered = sorted(times)
    return {
        "renderer": renderer,
        "width": width,
        "height": height,
        "samples": samples,
        "median_ms": statistics.median(times),
        "p95_ms": ordered[math.ceil(len(ordered) * .95) - 1],
        "times_ms": times,
        "png_sha256": digests,
    }


def main():
    parser = argparse.ArgumentParser(description="render request benchmark for a disposable running editor")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    parser.add_argument("--revision", required=True)
    parser.add_argument("--graphics", required=True, help="graphics backend, gpu and driver")
    parser.add_argument("--objects", type=int, default=32, choices=(1, 8, 32, 128))
    parser.add_argument("--repeats", type=int, default=15)
    parser.add_argument("--warmup", type=int, default=3)
    parser.add_argument("--width", type=int, default=320)
    parser.add_argument("--height", type=int, default=180)
    parser.add_argument("--samples", type=int, default=2)
    opts = parser.parse_args()
    if not (1 <= opts.repeats <= 1000 and 0 <= opts.warmup <= 100
            and 64 <= opts.width <= 3840 and 64 <= opts.height <= 2160
            and 1 <= opts.samples <= 256 and 1 <= opts.disposable_editor <= 65535):
        parser.error("invalid benchmark dimensions, repeat count, samples or port")
    url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
    rid = 0
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def call(name, /, *, raw=False, **args):
        nonlocal rid
        rid += 1
        data = json.dumps({
            "jsonrpc": "2.0", "id": rid, "method": "tools/call",
            "params": {"name": name, "arguments": args},
        }).encode()
        req = urllib.request.Request(url, data, headers={
            "Content-Type": "application/json", "Accept": "application/json",
        })
        with opener.open(req, timeout=180) as response:
            result = json.load(response)
        assert "error" not in result, result
        result = result["result"]
        assert not result.get("isError", False), (name, args, result)
        return result if raw else json.loads(result["content"][0]["text"])

    assert call("get_app_state")["assets_ready"]
    with tempfile.TemporaryDirectory(prefix="minions-render-bench-") as tmp:
        call("project_action", action="new", name="render-bench", folder=tmp)
        camera = call("create_object", type="camera", name="bench camera")["save_id"]
        for i in range(opts.objects):
            call("create_object", type="cube", name=f"cube {i}", values={
                "POS_X": ((i % 8) - 3.5) * 22,
                "POS_Y": (i // 8) * 22,
                "POS_Z": 8,
                "RGB_MUL": ("#C04040", "#4080C0", "#40A060")[i % 3],
            })
        depth = (opts.objects - 1) // 8 * 22
        call("camera_look_at", save_id=camera, pos=[0, -270, 180],
             target=[0, depth / 2, 10])
        call("set_playback", marker=0)
        call("project_action", action="save")
        results = [
            measure(call, camera, renderer, opts.width, opts.height,
                    opts.samples, opts.repeats, opts.warmup)
            for renderer in ("quick", "standard", "realistic")
        ]
    print(json.dumps({
        "schema": 1,
        "timing": "render_camera_frame end-to-end latency; includes png and http",
        "system": platform.platform(),
        "revision": opts.revision,
        "graphics": opts.graphics,
        "objects": opts.objects,
        "warmup": opts.warmup,
        "repeats": opts.repeats,
        "results": results,
    }, indent=2))


if __name__ == "__main__":
    main()
