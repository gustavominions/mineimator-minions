import argparse
import json
from pathlib import Path
import statistics


def main():
    parser = argparse.ArgumentParser(description="compare deferred and immediate MCP reply flushing")
    parser.add_argument("root", type=Path)
    opts = parser.parse_args()
    order = ("deferred-1", "flush-1", "flush-2", "deferred-2")
    benchmark = {m: json.loads((opts.root / m / "benchmark.json").read_text()) for m in order}
    traces = {m: json.loads((opts.root / m / "trace-report.json").read_text()) for m in order}
    pressure = {m: json.loads((opts.root / m / "backpressure.json").read_text()) for m in order}
    assert all(b["lights"] == 4 and b["groups"] == 3 for b in benchmark.values())
    result = {"order": order, "groups_per_path": 6, "renderers": {}, "backpressure": {}}
    for m in order:
        records = {}
        for line in (opts.root / m / "editor.log").read_text(errors="replace").splitlines():
            if "MCP_TIMING " in line:
                trace = json.loads(line.split("MCP_TIMING ", 1)[1])
                if trace["first_id"] >= 0:
                    records[trace["first_id"]] = trace
        for case in pressure[m]:
            for id_key, size_key in (("normal_id", "normal_body_bytes"), ("slow_id", "body_bytes")):
                trace = records[case[id_key]]
                assert trace["status"] == 200 and trace["rpc_count"] == 1
                assert trace["response_bytes"] >= case[size_key]
                assert trace["written_bytes"] == trace["response_bytes"], trace
                assert trace["closed_ns"] >= trace["enqueued_ns"] > 0
                if case["large"]:
                    assert trace["queued_bytes"] > 4 * 1024 * 1024 and trace["immediate_flush"] == 0, trace
                else:
                    assert 0 < trace["queued_bytes"] <= 4 * 1024 * 1024
                    assert trace["immediate_flush"] == int(m.startswith("flush")), trace
        result["backpressure"][m] = pressure[m]
    for i in range(2):
        assert len({pressure[m][i]["png_sha256"] for m in order}) == 1
    for renderer in ("standard", "realistic"):
        rows = {m: next(r for r in benchmark[m]["results"] if r["renderer"] == renderer) for m in order}
        reports = {m: next(r for r in traces[m]["renderers"] if r["renderer"] == renderer) for m in order}
        hashes = {tuple(group["png_sha256"]) for r in rows.values() for groups in r["runs"].values() for group in groups}
        assert len(hashes) == 1, (renderer, hashes)
        medians = {}
        for variant in ("deferred", "flush"):
            modes = {}
            for mode in ("single", "batch"):
                groups = [g for m in order if m.startswith(variant) for g in rows[m]["runs"][mode]]
                timings = [g for m in order if m.startswith(variant) for g in reports[m]["modes"][mode]["groups"]]
                assert len(groups) == len(timings) == 6
                expected = (4 if mode == "single" else 1) if variant == "flush" else 0
                assert all(t["immediate_flush_count"] == expected for t in timings), timings
                modes[mode] = {
                    "benchmark_median": {k: statistics.median(g[k] for g in groups) for k in (
                        "wall_ms", "preview_ms", "render_ms", "shadows_ms", "outside_preview_headers_ms")},
                    "trace_median": {k: statistics.median(t[k] for t in timings) for k in (
                        "pre_accept_ms", "post_enqueue_ms", "qt_first_write_ms", "ui_post_dispatch_ms",
                        "draw_post_dispatch_ms", "serialize_ms", "dispatch_minus_preview_ms",
                        "immediate_flush_count")},
                    "wall_samples_ms": [g["wall_ms"] for g in groups],
                }
            medians[variant] = modes
        result["renderers"][renderer] = {"png_sha256": list(next(iter(hashes))), "median": medians,
            "single_speedup": medians["deferred"]["single"]["benchmark_median"]["wall_ms"] /
                              medians["flush"]["single"]["benchmark_median"]["wall_ms"],
            "batch_speedup": medians["deferred"]["batch"]["benchmark_median"]["wall_ms"] /
                             medians["flush"]["batch"]["benchmark_median"]["wall_ms"]}
    result["clock_uncertainty_ms"] = {m: traces[m]["clock_uncertainty_ms"] for m in order}
    result["lost_ui_events"] = {m: traces[m]["lost_ui_events"] for m in order}
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
