import argparse
import json
from pathlib import Path
import statistics

parser = argparse.ArgumentParser()
parser.add_argument("inputs", nargs=4, type=Path)
opts = parser.parse_args()
runs = [json.loads(path.read_text(encoding="utf-8")) for path in opts.inputs]
assert [run["mode"] for run in runs] == ["insert", "sort", "sort", "insert"]
assert len({run["objects"] for run in runs}) == len({run["groups"] for run in runs}) == 1
groups = runs[0]["groups"]
assert all(len(run["rows"]) == groups * 3 for run in runs)

def parity(run):
    return [(row["renderer"], row["group"],
             [(item["frame"], item["png_sha256"], item["events"], item["orders"])
              for item in row["records"]]) for row in run["rows"]]

assert all(parity(run) == parity(runs[0]) for run in runs[1:]), "PNG or exact native list order differs"
result = {}
for renderer in ("quick", "standard", "realistic"):
    result[renderer] = {}
    for metric in ("sort_ms", "render_ms", "preview_ms", "wall_ms"):
        process = []
        for run in runs:
            samples = [sum(record[metric] for record in row["records"])
                       for row in run["rows"] if row["renderer"] == renderer]
            assert len(samples) == groups
            process.append(statistics.median(samples))
        a = statistics.median([process[0], process[3]])
        b = statistics.median([process[1], process[2]])
        result[renderer][metric] = {"baseline_ms": a, "candidate_ms": b,
                                    "ratio": a / b if b else None, "process_medians": process,
                                    "pair_speedups": [process[0] / process[1] if process[1] else None,
                                                      process[3] / process[2] if process[2] else None]}
print(json.dumps({"objects": runs[0]["objects"], "groups": groups, "exact": True,
                  "results": result}, sort_keys=True, indent=2))
