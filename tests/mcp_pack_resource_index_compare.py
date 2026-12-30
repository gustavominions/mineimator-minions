import argparse
import json
from pathlib import Path
import statistics

parser = argparse.ArgumentParser()
parser.add_argument("inputs", nargs=4, type=Path)
opts = parser.parse_args()
runs = [json.loads(path.read_text(encoding="utf-8")) for path in opts.inputs]
assert [run["mode"] for run in runs] == ["scan", "index", "index", "scan"]
assert len({run["resources"] for run in runs}) == len({run["groups"] for run in runs}) == 1
for run in runs[1:]:
    assert run["snapshots"] == runs[0]["snapshots"], "CPU atlas bytes/locations or resource ownership differs"

def parity(run):
    return [(row["phase"], row["renderer"], row["group"],
             [(item["frame"], item["png_sha256"],
               tuple((item["pack_texture"][kind]["calls"], item["pack_texture"][kind]["active"])
                     for kind in ("add", "free")))
              for item in row["records"]]) for row in run["rows"]]

assert all(parity(run) == parity(runs[0]) for run in runs[1:]), "native PNG or pack mapping work differs"

def metrics(row):
    records = row["records"]
    return {"scan_cpu_ms": sum(item["pack_texture"][kind]["cpu_ms"] for item in records for kind in ("add", "free")),
            "scanned": sum(item["pack_texture"][kind]["scanned"] for item in records for kind in ("add", "free")),
            "render_ms": sum(item["render_ms"] for item in records),
            "preview_ms": sum(item["preview_ms"] for item in records),
            "wall_ms": sum(item["wall_ms"] for item in records)}

results = {}
for phase in ("no_pack", "two_pack", "reloaded_pack_b", "pack_b", "reopen_no_pack"):
    results[phase] = {}
    for renderer in ("quick", "standard", "realistic"):
        output = {}
        for metric in ("scan_cpu_ms", "scanned", "render_ms", "preview_ms", "wall_ms"):
            medians = [statistics.median(metrics(row)[metric] for row in run["rows"]
                                         if row["phase"] == phase and row["renderer"] == renderer)
                       for run in runs]
            old = statistics.median([medians[0], medians[3]])
            new = statistics.median([medians[1], medians[2]])
            output[metric] = {"scan": old, "index": new, "speedup": old / new if new else None,
                              "process_medians": medians,
                              "paired_speedups": [medians[0] / medians[1] if medians[1] else None,
                                                  medians[3] / medians[2] if medians[2] else None]}
        results[phase][renderer] = output
print(json.dumps({"resources": runs[0]["resources"], "groups": runs[0]["groups"],
                  "exact_png_and_atlas": True, "results": results}, indent=2, sort_keys=True))
