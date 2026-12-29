import argparse
import json
from pathlib import Path
import statistics

parser = argparse.ArgumentParser()
parser.add_argument("root", type=Path)
mode = parser.add_mutually_exclusive_group(required=True)
mode.add_argument("--check", action="store_true")
mode.add_argument("--timing", action="store_true")
args = parser.parse_args()
order = ("six-1", "multi-1", "multi-2", "six-2") if args.timing else ("six-1", "multi-1")
bench = {name: json.loads((args.root / name / "benchmark.json").read_text()) for name in order}
assert all(b["lights"] == 4 and b["objects"] == 32 and b["groups"] == 7 for b in bench.values())
result = {"order": order, "renderers": {}}

def lines(name, prefix):
    for line in (args.root / name / "measured.log").read_text(errors="replace").splitlines():
        if prefix in line:
            yield json.loads(line.split(prefix, 1)[1])

for renderer in ("standard", "realistic"):
    reports = {name: next(r for r in bench[name]["results"] if r["renderer"] == renderer) for name in order}
    hashes = set()
    for name, report in reports.items():
        expected = 4 * (2 if renderer == "realistic" else 1)
        counts = (expected, expected) if name.startswith("multi") else (expected * 6, 0)
        for mode, samples in report["runs"].items():
            assert len(samples) == 7
            for sample in samples:
                hashes.add(tuple(sample["png_sha256"]))
                assert all(tuple(p) == counts for p in sample["point_shadow_passes"]), (name, renderer, sample)
    assert len(hashes) == 1, (renderer, hashes)
    result["renderers"][renderer] = {"preview_png_sha256": next(iter(hashes))}

if args.check:
    reference = None
    for name in order:
        native = {}
        started = False
        stages = 0
        for line in (args.root / name / "measured.log").read_text(errors="replace").splitlines():
            if "Preview pool stage: " in line:
                stage = json.loads(line.split("Preview pool stage: ", 1)[1])
                assert stage["mode"] == "baseline-check" and not stage["retained"]
                started = True
                stages += 1
            if not started or "Preview viewport hash: " not in line:
                continue
            v = json.loads(line.split("Preview viewport hash: ", 1)[1])
            if v["project"] != "render-batch" or v["marker"] != 5:
                continue
            assert len(v["scene"]) == len(v["gizmo"]) == 64, v
            key = (v["view"], v["width"], v["height"])
            pair = [v["scene"], v["gizmo"]]
            assert native.setdefault(key, pair) == pair, (name, key, native[key], pair)
        assert stages == 128, (name, stages)  # 2 renderers * 8 groups * 2 modes * 4 frames
        assert {key[0] for key in native} == {"main", "second"}, (name, native)
        if reference is None:
            reference = native
        else:
            assert native == reference, (name, native, reference)
    result["native_views"] = [{"view": k[0], "width": k[1], "height": k[2], "hashes": v}
                              for k, v in sorted(reference.items())]
else:
    for name in order:
        batches = list(lines(name, "Native view timing: "))
        assert batches and sum(batch["lost"] for batch in batches) == 0
        events = [e for batch in batches for e in batch["events"]]
        expected = (4, 4) if name.startswith("multi") else (24, 0)
        for renderer in ("standard", "realistic"):
            r = next(r for r in bench[name]["results"] if r["renderer"] == renderer)
            observed = {1: 0, 2: 0}
            for sample in r["runs"]["single"]:
                views = [e for e in events if e["kind"] == 1 and e["begin_ns"] < sample["end_ns"]
                         and e["end_ns"] > sample["begin_ns"]]
                for e in views:
                    assert e["role"] in observed and e["renderer"] == 1 and (e["point_passes"], e["multiview_passes"]) == expected, (name, renderer, e)
                    observed[e["role"]] += 1
            assert min(observed.values()) >= 7, (name, renderer, observed)
    for renderer in ("standard", "realistic"):
        for mode in ("single", "batch"):
            stats = {}
            for path, names in (("six", ("six-1", "six-2")), ("multi", ("multi-1", "multi-2"))):
                windows = []
                for name in names:
                    summary = json.loads((args.root / name / "summary.json").read_text())
                    assert summary["lost"] == 0
                    windows.extend(summary["renderers"][renderer][mode]["windows"])
                assert len(windows) == 14
                stats[path] = {stage: {k: statistics.median(w[stage][k] for w in windows)
                              for k in ("events", "overlap_ms", "storage_cpu_ms", "storage_updates",
                                        "storage_bytes", "point_passes") if k in windows[0][stage]}
                               for stage in ("gui_draw", "view_surface", "view_gizmos")}
                stats[path]["native_shadow_ms"] = statistics.median(
                    w["view_surface"]["passes_ms"].get("shadows", 0) for w in windows)
            result["renderers"][renderer][mode] = stats
print(json.dumps(result, indent=2))
