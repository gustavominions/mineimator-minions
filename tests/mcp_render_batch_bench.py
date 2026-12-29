import argparse
import base64
import hashlib
import json
import platform
import statistics
import struct
import tempfile
import time
import urllib.request


def digest(item, width=None, height=None):
    assert item["mimeType"] == "image/png"
    png = base64.b64decode(item["data"], validate=True)
    assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
    if width is not None:
        assert struct.unpack(">II", png[16:24]) == (width, height)
    return hashlib.sha256(png).hexdigest()


def measure(request, camera, renderer, frames, width, height, samples, batch):
    calls = [("render_camera_frame", dict(camera_save_id=camera, renderer=renderer,
              width=width, height=height, samples=samples, frame=frame, profile=True))
             for frame in frames]
    start = time.perf_counter()
    results = request(calls, batch)
    wall = (time.perf_counter() - start) * 1000
    hashes = []
    server = 0
    for frame, result in zip(frames, results):
        meta = json.loads(result["content"][0]["text"])
        assert meta["frame"] == frame
        hashes.append(digest(result["content"][1], width, height))
        server += meta["timing_ms"]["total"]
    assert len(results) == len(frames)
    return {"wall_ms": wall, "preview_ms": server, "outside_preview_ms": wall - server,
            "png_sha256": hashes}


def main():
    parser = argparse.ArgumentParser(description="compare single and batched render calls on a disposable editor")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    parser.add_argument("--revision", required=True)
    parser.add_argument("--graphics", required=True)
    parser.add_argument("--objects", type=int, choices=(8, 32, 128), default=32)
    parser.add_argument("--groups", type=int, default=5)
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

    def request(calls, batch=False):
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
            with opener.open(req, timeout=180) as response:
                return json.load(response)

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
        call("set_playback", marker=5)
        call("project_action", action="save")
        before = call("get_app_state")
        cube_before = call("get_timeline", save_id=cube)
        assert before["timeline_marker"] == 5
        frames = [0, 10, 10, 0]
        results = []
        for renderer in ("quick", "standard", "realistic"):
            runs = {"single": [], "batch": []}
            viewport_before = capture()
            for i in range(opts.groups + 1):
                modes = ("single", "batch") if i % 2 == 0 else ("batch", "single")
                pair = {}
                for mode in modes:
                    pair[mode] = measure(request, camera, renderer, frames, opts.width,
                                         opts.height, opts.samples, mode == "batch")
                    assert call("get_app_state") == before
                    cube_after = call("get_timeline", save_id=cube)
                    assert cube_after["world_pos"] == cube_before["world_pos"]
                    assert cube_after["values"] == cube_before["values"]
                assert pair["single"]["png_sha256"] == pair["batch"]["png_sha256"], pair
                a, b, c, d = pair["single"]["png_sha256"]
                assert a == d and b == c and a != b, pair
                if i:
                    for mode in modes:
                        runs[mode].append(pair[mode])
            results.append({
                "renderer": renderer, "frames": frames,
                "viewport_before_sha256": viewport_before, "viewport_after_sha256": capture(),
                "median_ms": {mode: {k: statistics.median(x[k] for x in samples)
                    for k in ("wall_ms", "preview_ms", "outside_preview_ms")}
                    for mode, samples in runs.items()},
                "runs": runs,
            })
    print(json.dumps({
        "timing": "four previews per group, sequential versus one JSON-RPC batch",
        "viewport_hashes": "informational only; whole UI may change between captures",
        "system": platform.platform(), "revision": opts.revision, "graphics": opts.graphics,
        "objects": opts.objects, "width": opts.width, "height": opts.height,
        "samples": opts.samples, "groups": opts.groups, "results": results,
    }, indent=2))


if __name__ == "__main__":
    main()
