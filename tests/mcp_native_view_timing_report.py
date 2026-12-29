import argparse
import json
from pathlib import Path
import statistics

parser = argparse.ArgumentParser()
parser.add_argument("log", type=Path)
parser.add_argument("benchmark", type=Path)
args = parser.parse_args()
report = json.loads(args.benchmark.read_text())
events = []
lost = 0
for line in args.log.read_text(errors="replace").splitlines():
    if "Native view timing: " not in line:
        continue
    batch = json.loads(line.split("Native view timing: ", 1)[1])
    lost += batch["lost"]
    events.extend(batch["events"])
assert events and lost == 0, (len(events), lost)
assert all(e["end_ns"] >= e["begin_ns"] for e in events)
assert report["lights"] == 4 and report["groups"] == 7
for e in events:
    if not e["kind"]:
        continue
    assert e["storage_entries_lost"] == 0, e
    entries = e["storage_entries"]
    assert sum(v[6] for v in entries) == e["storage_updates"], e
    assert sum(v[7] for v in entries) == e["storage_bytes"], e
    assert abs(sum(v[8] for v in entries) / 1e6 - e["storage_cpu_ms"]) < 1e-6, e

def storage_histogram(selected):
    bins = {}
    for e in selected:
        for v in e["storage_entries"]:
            key = tuple(v[:6])
            entry = bins.setdefault(key, [0, 0, 0])
            for i in range(3):
                entry[i] += v[i + 6]
    return [list(k) + v for k, v in sorted(bins.items(), key=lambda item: item[1][1], reverse=True)]

def window(begin, end):
    found = [e for e in events if e["begin_ns"] < end and e["end_ns"] > begin]
    result = {}
    for kind, name in ((0, "gui_draw"), (1, "view_surface"), (2, "view_gizmos")):
        selected = [e for e in found if e["kind"] == kind]
        times = [max(0, min(e["end_ns"], end) - max(e["begin_ns"], begin)) / 1e6 for e in selected]
        result[name] = {"events": len(times), "overlap_ms": sum(times)}
        if kind:
            result[name].update(storage_updates=sum(e["storage_updates"] for e in selected),
                                storage_bytes=sum(e["storage_bytes"] for e in selected),
                                storage_cpu_ms=sum(e["storage_cpu_ms"] for e in selected),
                                point_passes=sum(e["point_passes"] for e in selected),
                                storage_histogram=storage_histogram(selected),
                                passes_ms={k: sum(e["passes_ms"][k] for e in selected)
                                    for k in next(iter(selected), {"passes_ms": {}})["passes_ms"]},
                                roles=sorted({e["role"] for e in selected}),
                                renderers=sorted({e["renderer"] for e in selected}),
                                dimensions=sorted({(e["width"], e["height"]) for e in selected}))
    return result
idle = window(*report["native_idle_ns"])
assert idle["gui_draw"]["events"] > 0, "monotonic clock alignment or UI draw missing"
summary = {"lost": lost, "events": len(events), "idle": idle, "renderers": {}}
for result in report["results"]:
    runs = result["runs"]
    assert len(runs["single"]) == len(runs["batch"]) == 7
    digests = {tuple(run["png_sha256"]) for mode in runs.values() for run in mode}
    assert len(digests) == 1
    modes = {}
    for mode, samples in runs.items():
        windows = [window(s["begin_ns"], s["end_ns"]) for s in samples]
        assert all(w["gui_draw"]["overlap_ms"] <= (s["end_ns"] - s["begin_ns"]) / 1e6 + .01
                   for w, s in zip(windows, samples))
        modes[mode] = {"windows": windows, "median": {}}
        for stage in ("gui_draw", "view_surface", "view_gizmos"):
            modes[mode]["median"][stage] = {k: statistics.median(w[stage][k] for w in windows)
                for k in ("events", "overlap_ms", "storage_updates", "storage_bytes", "storage_cpu_ms")
                if k in windows[0][stage]}
        modes[mode]["native_roles"] = sorted({role for w in windows
            for role in w["view_surface"].get("roles", [])})
    assert modes["single"]["median"]["view_surface"]["events"] > 0
    assert set(modes["single"]["native_roles"]) == {1, 2}
    summary["renderers"][result["renderer"]] = modes
print(json.dumps(summary, indent=2))
