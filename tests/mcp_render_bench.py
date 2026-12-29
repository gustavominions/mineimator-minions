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


def measure(call, camera, renderer, width, height, samples, repeats, warmup, profile=False):
    times = []
    digests = []
    stages = []
    passes = []
    clients = []
    storage = []
    for i in range(warmup + repeats):
        start = time.perf_counter()
        client = {} if profile else None
        result = call("render_camera_frame", raw=True, client_timing=client, camera_save_id=camera,
                      renderer=renderer, width=width, height=height,
                      samples=samples, frame=0, **({"profile": True} if profile else {}))
        elapsed = (time.perf_counter() - start) * 1000
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", png[16:24]) == (width, height)
        if i >= warmup:
            times.append(elapsed)
            digests.append(hashlib.sha256(png).hexdigest())
            if profile:
                meta = json.loads(result["content"][0]["text"])
                timing = meta["timing_ms"]
                assert set(timing) == {"setup", "animate", "render", "readback_encode", "read_png", "save", "response", "restore", "total"}
                assert all(math.isfinite(v) and v >= 0 for v in timing.values())
                assert math.isclose(sum(v for k, v in timing.items() if k != "total"), timing["total"], abs_tol=1e-6)
                stages.append(timing)
                allocations = meta["framebuffer_storage"]
                assert set(allocations) == {"setup", "jitter", "prepasses", "gbuffers", "shadows", "indirect_ssao",
                                            "lighting", "atmosphere", "effects", "sample_output", "resolve_post",
                                            "outside_render_high", "total"}
                for entry in allocations.values():
                    assert set(entry) == {"updates", "requested_bytes", "cpu_ms"}
                    assert all(math.isfinite(v) and v >= 0 for v in entry.values())
                total = allocations["total"]
                for field in total:
                    assert math.isclose(sum(entry[field] for k, entry in allocations.items() if k != "total"),
                                        total[field], abs_tol=1e-6)
                assert total["cpu_ms"] <= timing["render"] + 1e-6
                storage.append(allocations)
                if renderer != "quick":
                    stage = meta["render_pass_ms"]
                    assert set(stage) == {"setup", "jitter", "prepasses", "gbuffers", "shadows", "indirect_ssao",
                                          "lighting", "atmosphere", "effects", "sample_output", "resolve_post"}
                    assert all(math.isfinite(v) and v >= 0 for v in stage.values())
                    assert sum(stage.values()) <= timing["render"] + 1e-6
                    passes.append(stage)
                else:
                    assert "render_pass_ms" not in meta
                clients.append(client)
    ordered = sorted(times)
    report = {
        "renderer": renderer,
        "width": width,
        "height": height,
        "samples": samples,
        "median_ms": statistics.median(times),
        "p95_ms": ordered[math.ceil(len(ordered) * .95) - 1],
        "times_ms": times,
        "png_sha256": digests,
    }
    if stages:
        report["stage_median_ms"] = {k: statistics.median(s[k] for s in stages) for k in stages[0]}
        report["stage_times_ms"] = stages
        report["client_median_ms"] = {k: statistics.median(s[k] for s in clients) for k in clients[0]}
        report["client_times_ms"] = clients
        report["storage_median"] = {k: {field: statistics.median(s[k][field] for s in storage)
            for field in storage[0][k]} for k in storage[0]}
        report["storage_samples"] = storage
    if passes:
        report["pass_median_ms"] = {k: statistics.median(s[k] for s in passes) for k in passes[0]}
        report["pass_times_ms"] = passes
    return report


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
    parser.add_argument("--profile", action="store_true", help="collect editor stage wall times")
    parser.add_argument("--diagnose-scheduling", action="store_true", help="compare immediate ping and two-render batches")
    opts = parser.parse_args()
    if not (1 <= opts.repeats <= 1000 and 0 <= opts.warmup <= 100
            and 64 <= opts.width <= 3840 and 64 <= opts.height <= 2160
            and 1 <= opts.samples <= 256 and 1 <= opts.disposable_editor <= 65535):
        parser.error("invalid benchmark dimensions, repeat count, samples or port")
    if opts.diagnose_scheduling and not opts.profile:
        parser.error("--diagnose-scheduling requires --profile")
    url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
    rid = 0
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def exchange(request, client_timing=None):
        data = json.dumps(request).encode()
        req = urllib.request.Request(url, data, headers={
            "Content-Type": "application/json", "Accept": "application/json",
        })
        start = time.perf_counter()
        with opener.open(req, timeout=180) as response:
            headers = time.perf_counter()
            body = response.read()
        read = time.perf_counter()
        result = json.loads(body)
        parsed = time.perf_counter()
        if client_timing is not None:
            client_timing.update(headers=(headers - start) * 1000,
                                 body=(read - headers) * 1000,
                                 json=(parsed - read) * 1000)
        return result

    def call(name, /, *, raw=False, client_timing=None, rpc_method="tools/call", **args):
        nonlocal rid
        rid += 1
        result = exchange({
            "jsonrpc": "2.0", "id": rid, "method": rpc_method,
            "params": {"name": name, "arguments": args} if rpc_method == "tools/call" else {},
        }, client_timing)
        assert "error" not in result, result
        result = result["result"]
        assert not result.get("isError", False), (name, args, result)
        return result if raw else json.loads(result["content"][0]["text"])

    def measure_ping():
        samples = []
        for i in range(opts.warmup + opts.repeats):
            timing = {}
            start = time.perf_counter()
            assert call("ping", raw=True, client_timing=timing, rpc_method="ping") == {}
            timing["total"] = (time.perf_counter() - start) * 1000
            if i >= opts.warmup:
                samples.append(timing)
        return {"median_ms": {k: statistics.median(s[k] for s in samples) for k in samples[0]},
                "samples_ms": samples}

    def diagnose_scheduling(camera, renderer, baseline):
        nonlocal rid
        args = {
            "camera_save_id": camera, "renderer": renderer,
            "width": opts.width, "height": opts.height,
            "samples": opts.samples, "frame": 0, "profile": True,
        }
        expected = set(baseline["png_sha256"])
        assert len(expected) == 1, baseline

        def inspect(result):
            assert not result.get("isError", False), result
            png = base64.b64decode(result["content"][1]["data"], validate=True)
            assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
            assert struct.unpack(">II", png[16:24]) == (opts.width, opts.height)
            digest = hashlib.sha256(png).hexdigest()
            assert digest in expected, digest
            handler = json.loads(result["content"][0]["text"])["timing_ms"]["total"]
            assert math.isfinite(handler) and handler >= 0
            return {"png_sha256": digest, "handler_ms": handler}

        pairs = []
        batches = []
        for i in range(opts.warmup + opts.repeats):
            render_timing = {}
            ping_timing = {}
            start = time.perf_counter()
            render = call("render_camera_frame", raw=True, client_timing=render_timing, **args)
            midpoint = time.perf_counter()
            assert call("ping", raw=True, client_timing=ping_timing, rpc_method="ping") == {}
            end = time.perf_counter()
            sample = inspect(render)
            sample["render_total_ms"] = (midpoint - start) * 1000
            sample["ping_total_ms"] = (end - midpoint) * 1000
            sample["pair_total_ms"] = (end - start) * 1000
            sample["render_client_ms"] = render_timing
            sample["ping_client_ms"] = ping_timing
            if i >= opts.warmup:
                pairs.append(sample)

        for i in range(opts.warmup + opts.repeats):
            requests = []
            for _ in range(2):
                rid += 1
                requests.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                                 "params": {"name": "render_camera_frame", "arguments": args}})
            client = {}
            start = time.perf_counter()
            reply = exchange(requests, client)
            elapsed = (time.perf_counter() - start) * 1000
            assert isinstance(reply, list) and len(reply) == len(requests), reply
            by_id = {item["id"]: item for item in reply}
            assert set(by_id) == {req["id"] for req in requests}
            items = []
            for req in requests:
                item = by_id[req["id"]]
                assert "error" not in item, item
                items.append(inspect(item["result"]))
            if i >= opts.warmup:
                batches.append({"total_ms": elapsed, "client_ms": client, "renders": items})
        return {
            "render_ping_pairs": pairs,
            "batch_two_renders": batches,
            "pair_render_median_ms": statistics.median(p["render_total_ms"] for p in pairs),
            "post_render_ping_median_ms": statistics.median(p["ping_total_ms"] for p in pairs),
            "pair_median_ms": statistics.median(p["pair_total_ms"] for p in pairs),
            "batch_median_ms": statistics.median(b["total_ms"] for b in batches),
        }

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
        results = []
        for renderer in ('quick', 'standard', 'realistic'):
            ping = measure_ping() if opts.profile else None
            result = measure(call, camera, renderer, opts.width, opts.height,
                             opts.samples, opts.repeats, opts.warmup, opts.profile)
            if ping is not None:
                result['ping'] = ping
            if opts.diagnose_scheduling:
                result['scheduling'] = diagnose_scheduling(camera, renderer, result)
            results.append(result)
    print(json.dumps({
        "schema": 1,
        "timing": "render_camera_frame end-to-end latency; includes png and http",
        "system": platform.platform(),
        "revision": opts.revision,
        "graphics": opts.graphics,
        "objects": opts.objects,
        "profile": opts.profile,
        "diagnose_scheduling": opts.diagnose_scheduling,
        "warmup": opts.warmup,
        "repeats": opts.repeats,
        "results": results,
    }, indent=2))


if __name__ == "__main__":
    main()
