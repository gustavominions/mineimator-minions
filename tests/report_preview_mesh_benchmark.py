from pathlib import Path
from statistics import median
import json
import re
import sys

def require(ok, msg):
    if not ok:
        raise SystemExit(msg)

lines = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
cases = ("dense", "terrain", "sparse", "checker", "mixed", "uniform")
abba = "ABBA"
cases_seen = {}
samples = {}
bw = {}
boundaries = {}
world = {}
for line in lines:
    if line.startswith("PREVIEW_MESH_CASE "):
        match = re.fullmatch(r"PREVIEW_MESH_CASE (\w+) chunks=(\d+) blocks=(\d+) mixed=(\d+) solid=(\d+) transparent=(\d+) wet_air=(\d+) hidden_bedrock=(\d+) vertices=(\d+) indices=(\d+) sha=([0-9a-f]{64})", line)
        require(match is not None, "invalid case record")
        case, *counts, sha = match.groups()
        require(case not in cases_seen and case in cases, "duplicate or unknown case")
        record = dict(zip(("chunks", "blocks", "mixed", "solid", "transparent", "wet_air", "hidden_bedrock", "vertices", "indices"), map(int, counts)))
        require(record["chunks"] == 16 and record["blocks"] > 0 and record["vertices"] > 0 and record["indices"] > 0 and record["indices"] % 6 == 0, "empty benchmark case")
        require((record["mixed"] == 0) == (case == "uniform"), "invalid mixed case input")
        if case == "mixed":
            require(all(record[k] > 0 for k in ("solid", "transparent", "wet_air", "hidden_bedrock")), "missing explicit material controls")
        cases_seen[case] = {**record, "sha": sha}
    elif line.startswith("PREVIEW_MESH_SAMPLE "):
        match = re.fullmatch(r"PREVIEW_MESH_SAMPLE (\w+) cold=([01]) sample=(\d+) variant=([AB]) ns=(\d+) exact=1", line)
        require(match is not None, "invalid benchmark sample")
        case, cold, i, variant, ns = match.groups()
        i, ns, cold = int(i), int(ns), int(cold)
        require(case in cases and i < 12 and variant == abba[i % 4] and ns > 0, "invalid ABBA benchmark order")
        key = (case, cold)
        row = samples.setdefault(key, {})
        require(i not in row, "duplicate benchmark sample")
        row[i] = (variant, ns)
    elif line.startswith("PREVIEW_MESH_BANDWIDTH "):
        match = re.fullmatch(r"PREVIEW_MESH_BANDWIDTH sample=(\d+) bytes=(\d+) ns=(\d+)", line)
        require(match is not None, "invalid bandwidth sample")
        i, count, ns = map(int, match.groups())
        require(i < 7 and i not in bw and count == 64 * 1024 * 1024 and ns > 0, "invalid bandwidth measurement")
        bw[i] = count / ns
    elif line.startswith("PREVIEW_MESH_BOUNDARY "):
        match = re.fullmatch(r"PREVIEW_MESH_BOUNDARY mode=(\d+) vertices=(\d+) indices=(\d+) exact=1", line)
        require(match is not None, "invalid boundary record")
        mode, vertices, indices = map(int, match.groups())
        require(mode < 9 and mode not in boundaries and vertices > 0 and indices > 0 and indices % 6 == 0, "empty or duplicate boundary")
        boundaries[mode] = (vertices, indices)
    elif line.startswith("PREVIEW_MESH_WORLD "):
        match = re.fullmatch(r"PREVIEW_MESH_WORLD sample=(\d+) variant=([AB]) ns=(\d+) vertices=(\d+) indices=(\d+) geometry=1 pixels=1 export=1 source=1", line)
        require(match is not None, "invalid actual world record")
        i, variant, ns, vertices, indices = match.groups()
        i, ns, vertices, indices = map(int, (i, ns, vertices, indices))
        require(i < 8 and i not in world and variant == abba[i % 4] and ns > 0 and vertices > 0 and indices > 0, "invalid native region sample")
        world[i] = (variant, ns, vertices, indices)
require(set(cases_seen) == set(cases), "missing benchmark case")
require(set(bw) == set(range(7)) and set(boundaries) == set(range(9)) and set(world) == set(range(8)), "missing bandwidth, boundary, or actual world evidence")
require(lines.count("PREVIEW_MESH_RESULT exact=1") == 1, "native result missing or repeated")
require(len(samples) == 12, "wrong benchmark groups")
def stats(row, n):
    require(set(row) == set(range(n)), "missing benchmark sample")
    a = [value[1] / 1e6 for value in row.values() if value[0] == "A"]
    b = [value[1] / 1e6 for value in row.values() if value[0] == "B"]
    pairs = [((row[i][1] + row[i + 3][1]) / (row[i + 1][1] + row[i + 2][1])) for i in range(0, n, 4)]
    return {"a_ms": a, "b_ms": b, "a_median_ms": median(a), "b_median_ms": median(b), "paired_speedup": pairs, "median_pair_speedup": median(pairs)}
results = {}
for case in cases:
    results[case] = {**cases_seen[case], "warm": stats(samples[(case, 0)], 12), "cold": stats(samples[(case, 1)], 12)}
require(len({(v[2], v[3]) for v in world.values()}) == 1, "actual aggregate mesh dimensions changed")
output = {"payload_gb_s": median(bw[i] for i in range(1, 7)), "copy_gb_s_samples": bw, "cases": results, "boundaries": boundaries, "region_load_and_mesh": stats(world, 8)}
print(json.dumps(output, indent=2))
