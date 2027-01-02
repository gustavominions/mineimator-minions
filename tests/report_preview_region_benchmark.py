from pathlib import Path
from statistics import median
import hashlib
import json
import re
import sys

def require(ok, message):
    if not ok:
        raise SystemExit(message)

lines = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
root = Path(sys.argv[2])
directories = list(root.glob("preview-region-profile-*"))
require(len(directories) == 1, "missing or duplicate region fixture root")
fixture = directories[0]
cases = ("terrain", "dense", "village", "cave")
pairs = ("AC",)
bw = {}
metadata = {}
samples = {}
fields = ("wall_ns", "load_ns", "read_ns", "gen_ns", "aggregate_ns", "triangle_cpu_ns")
for line in lines:
    if line.startswith("PREVIEW_MESH_BANDWIDTH "):
        m = re.fullmatch(r"PREVIEW_MESH_BANDWIDTH sample=(\d+) bytes=(\d+) ns=(\d+)", line)
        require(m is not None, "invalid bandwidth record")
        i, size, ns = map(int, m.groups())
        require(i not in bw and i < 7 and size == 64 * 1024 * 1024 and ns > 0, "invalid bandwidth measurement")
        bw[i] = size / ns
    elif line.startswith("PREVIEW_REGION_CASE "):
        m = re.fullmatch(r"PREVIEW_REGION_CASE (\w+) chunks=(\d+) region_bytes=(\d+) vertices=(\d+) indices=(\d+) sha=([0-9a-f]{64}) region_sha=([0-9a-f]{64}) level_sha=([0-9a-f]{64})", line)
        require(m is not None, "invalid region case")
        name, chunks, size, vertices, indices, mesh_sha, region_sha, level_sha = m.groups()
        chunks, size, vertices, indices = map(int, (chunks, size, vertices, indices))
        require(name in cases and name not in metadata and chunks == 64 and size > 0 and vertices > 0 and indices > 0 and indices % 6 == 0, "invalid region case counts")
        data = (fixture / name / "dimensions/minecraft/overworld/region/r.0.0.mca").read_bytes()
        level = (fixture / name / "level.dat").read_bytes()
        require(len(data) == size and hashlib.sha256(data).hexdigest() == region_sha and hashlib.sha256(level).hexdigest() == level_sha, "archived source bytes differ")
        metadata[name] = {"chunks": chunks, "region_bytes": size, "vertices": vertices, "indices": indices, "mesh_sha":mesh_sha,"region_sha":region_sha,"level_sha":level_sha}
    elif line.startswith("PREVIEW_REGION_SAMPLE "):
        m = re.fullmatch(r"PREVIEW_REGION_SAMPLE (\w+) pair=(AC) sample=(\d+) variant=([AC]) ns=(\d+) load_ns=(\d+) read_ns=(\d+) gen_ns=(\d+) aggregate_ns=(\d+) triangle_cpu_ns=(\d+) exact=1 source=1", line)
        require(m is not None, "invalid region trial")
        name, pair, sample, variant, *values = m.groups()
        i = int(sample)
        expected = pair[1] if i % 4 in (1, 2) else pair[0]
        require(name in cases and pair in pairs and i < 24 and variant == expected, "wrong region ABBA order")
        row = samples.setdefault((name, pair), {})
        require(i not in row, "duplicate region trial")
        record = dict(zip(fields, map(int, values)))
        require(all(v > 0 for v in record.values()) and record["wall_ns"] == record["load_ns"] + record["aggregate_ns"], "invalid actual wall phases")
        row[i] = {"variant":variant, **record}
require(set(bw) == set(range(7)) and set(metadata) == set(cases), "incomplete region profile")
require(set(samples) == {(case,pair) for case in cases for pair in pairs}, "missing region comparisons")
require(lines.count("PREVIEW_REGION_RESULT exact=1") == 1, "native region result missing or duplicate")
def p95(values):
    return sorted(values)[int(len(values)*.95+.999999)-1]
results = {}
for case in cases:
    results[case] = {"source": metadata[case], "comparisons": {}}
    for pair in pairs:
        row = samples[(case, pair)]
        require(set(row) == set(range(24)), "missing region ABBA samples")
        stats = {}
        for metric in fields:
            a = [v[metric]/1e6 for v in row.values() if v["variant"] == pair[0]]
            b = [v[metric]/1e6 for v in row.values() if v["variant"] == pair[1]]
            ratios = [(row[i][metric]+row[i+3][metric])/(row[i+1][metric]+row[i+2][metric]) for i in range(0,24,4)]
            stats[metric] = {"a_ms":a,"b_ms":b,"a_median_ms":median(a),"b_median_ms":median(b),"a_p95_ms":p95(a),"b_p95_ms":p95(b),"paired_speedup":ratios,"median_pair_speedup":median(ratios)}
        results[case]["comparisons"][pair]=stats
print(json.dumps({"payload_gb_s":median(bw[i] for i in range(1,7)),"region_cases":results},indent=2))
