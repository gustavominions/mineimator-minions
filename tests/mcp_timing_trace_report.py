import argparse
import json
from pathlib import Path
import statistics


def union_overlap(intervals, start, end):
    clipped = sorted((max(start, a), min(end, b)) for a, b in intervals if a < end and b > start)
    total = 0
    last = start
    for a, b in clipped:
        a = max(a, last)
        if b > a:
            total += b - a
            last = b
    return total


def main():
    parser = argparse.ArgumentParser(description="correlate MCP transport trace with paired preview benchmark")
    parser.add_argument("editor_log", type=Path)
    parser.add_argument("benchmark_json", type=Path)
    opts = parser.parse_args()
    benchmark = json.loads(opts.benchmark_json.read_text())
    records = {}
    events = {}
    lost_events = 0
    for line in opts.editor_log.read_text(errors="replace").splitlines():
        if "MCP_TIMING " not in line:
            continue
        trace = json.loads(line.split("MCP_TIMING ", 1)[1])
        if trace["first_id"] >= 0:
            records[(trace["first_id"], trace["last_id"])] = trace
        lost_events += trace["lost_ui_events"]
        for seq, stage, start, end in trace["ui"]:
            assert start <= end
            assert seq not in events
            events[seq] = (stage, start, end)
    assert records and events

    def server(client):
        result = records[(client["first_id"], client["last_id"])]
        assert result["rpc_count"] == client["rpc_count"] and result["status"] == 200, result
        return result

    calibration = benchmark["clock_calibration"]
    assert len(calibration) >= 5
    lower = max(server(p)["send_begin_ns"] - p["headers_ns"] for p in calibration)
    upper = min(server(p)["accepted_ns"] - p["start_ns"] for p in calibration)
    assert lower <= upper, (lower, upper)
    offset = (lower + upper) / 2
    uncertainty = (upper - lower) / 2 / 1e6
    intervals = {}
    for stage, start, end in events.values():
        intervals.setdefault(stage, []).append((start, end))
    ui = intervals.get("timer", []) + intervals.get("paint", [])

    def overlap(values, start, end):
        return union_overlap(values, start, max(start, end)) / 1e6

    def one(client):
        t = server(client)
        start = client["start_ns"] + offset
        headers = client["headers_ns"] + offset
        values = {
            "pre_accept_ms": (t["accepted_ns"] - start) / 1e6,
            "accept_to_ready_ms": (t["ready_ns"] - t["accepted_ns"]) / 1e6,
            "ready_to_parsed_ms": (t["parsed_ns"] - t["ready_ns"]) / 1e6,
            "json_parse_ms": (t["json_parsed_ns"] - t["parsed_ns"]) / 1e6,
            "pre_dispatch_ms": (t["dispatch_begin_ns"] - start) / 1e6,
            "dispatch_ms": t["dispatch_ns"] / 1e6,
            "serialize_ms": t["serialize_ns"] / 1e6,
            "dispatch_other_ms": (t["dispatch_end_ns"] - t["dispatch_begin_ns"] -
                                  t["dispatch_ns"] - t["serialize_ns"]) / 1e6,
            "send_enqueue_ms": (t["enqueued_ns"] - t["send_begin_ns"]) / 1e6,
            "post_dispatch_ms": (headers - t["dispatch_end_ns"]) / 1e6,
            "post_enqueue_ms": (headers - t["enqueued_ns"]) / 1e6,
            "qt_first_write_ms": (t["first_written_ns"] - t["enqueued_ns"]) / 1e6 if t["first_written_ns"] else None,
            "qt_close_ms": (t["closed_ns"] - t["enqueued_ns"]) / 1e6,
            "immediate_flush_count": t.get("immediate_flush", 0),
            "queued_bytes": t.get("queued_bytes", 0),
            "ui_pre_accept_ms": overlap(ui, start, t["accepted_ns"]),
            "ui_pre_dispatch_ms": overlap(ui, start, t["dispatch_begin_ns"]),
            "ui_post_dispatch_ms": overlap(ui, t["dispatch_end_ns"], headers),
            "ui_post_enqueue_ms": overlap(ui, t["enqueued_ns"], headers),
            "ui_during_dispatch_ms": overlap(ui, t["dispatch_begin_ns"], t["dispatch_end_ns"]),
        }
        for stage in ("step", "draw", "present", "paint"):
            values[f"{stage}_pre_dispatch_ms"] = overlap(intervals.get(stage, []), start, t["dispatch_begin_ns"])
            values[f"{stage}_post_dispatch_ms"] = overlap(intervals.get(stage, []), t["dispatch_end_ns"], headers)
        return values

    result = {"clock_offset_ns": offset, "clock_uncertainty_ms": uncertainty,
              "lost_ui_events": lost_events, "renderers": []}
    for r in benchmark["results"]:
        output = {"renderer": r["renderer"], "modes": {}}
        for mode, groups in r["runs"].items():
            aggregate = []
            for group in groups:
                samples = [one(c) for c in group["http_trace"]]
                metrics = {k: sum(s[k] for s in samples if s[k] is not None)
                           for k in samples[0]}
                metrics["preview_ms"] = group["preview_ms"]
                metrics["wall_ms"] = group["wall_ms"]
                metrics["dispatch_minus_preview_ms"] = metrics["dispatch_ms"] - group["preview_ms"]
                metrics["ui_outside_dispatch_ms"] = metrics["ui_pre_dispatch_ms"] + metrics["ui_post_dispatch_ms"]
                aggregate.append(metrics)
            output["modes"][mode] = {"groups": aggregate, "median": {
                k: statistics.median(m[k] for m in aggregate) for k in aggregate[0]}}
        result["renderers"].append(output)
    result["notes"] = {
        "clock": "client and server monotonic offset bounded by ping send/accept windows; cross-clock metrics use midpoint",
        "ui": "timer and widget paint intervals unioned, nested step/draw/present reported separately",
        "socket": "Qt bytesWritten is a notification, not kernel packet arrival; pre-accept includes TCP and scheduler",
        "timing": "diagnostic run, not performance acceptance baseline; tracing adds small measurement overhead"}
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
