import json
import math
import pathlib
import re
import statistics as st
import sys

root = pathlib.Path(sys.argv[1])
names = ("dense", "terrain", "sparse", "checker", "mixed", "uniform")
order = "ACCAACCA"
cases, trials, bandwidth = {}, [], []
for i, variant in enumerate(order):
    log = (root / f"trial-{i}-{variant}.log").read_text(encoding="utf-8", errors="replace")
    assert log.count("PREVIEW_EMISSION_RESULT exact=1") == 1
    assert log.count("preview packed vertex keys and expanded triangles verified") == 1
    rows = re.findall(r"PREVIEW_EMISSION_CASE (\w+) vertices=(\d+) indices=(\d+) raw=([0-9a-f]{64}) semantic=([0-9a-f]{64})", log)
    assert tuple(r[0] for r in rows) == names
    for name, v, ix, raw, semantic in rows:
        v, ix = map(int, (v, ix))
        assert v > 0 and ix > 0 and ix % 6 == 0
        c = cases.setdefault(name, {"vertices": v, "indices": ix, "semantic": semantic, "raw": {}})
        assert (c["vertices"], c["indices"], c["semantic"]) == (v, ix, semantic), (name, i)
        c["raw"].setdefault(variant, []).append(raw)
    rows = re.findall(r"PREVIEW_MESH_BANDWIDTH sample=(\d+) bytes=(\d+) ns=(\d+)", log)
    assert [int(r[0]) for r in rows] == list(range(7))
    assert all(int(n) == 67108864 and int(ns)>0 for _, n, ns in rows)
    bandwidth.append(st.median(int(n)/int(ns) for _, n, ns in rows))
    rows = re.findall(r"PREVIEW_EMISSION_SAMPLE (\w+) cold=(\d+) sample=(\d+) ns=(\d+) exact=1", log)
    expected = [(name,str(cold),str(n)) for name in names for cold in range(2) for n in range(36 if name=="uniform" else 12)]
    assert [r[:3] for r in rows] == expected
    assert all(int(r[3])>0 for r in rows)
    sample = {}
    for name in names:
        for cold in range(2):
            values = sorted(int(ns) for k,c,_,ns in rows if k==name and int(c)==cold)
            sample[(name,cold)] = (st.median(values),values[math.ceil(len(values)*.95)-1])
    trials.append(sample)
results = {}
for name in names:
    for cold in range(2):
        key = name,cold
        pair = [trials[a][key][0]/trials[c][key][0] for a,c in ((0,1),(3,2),(4,5),(7,6))]
        a,c = [[t[key] for t,v in zip(trials,order) if v==variant] for variant in "AC"]
        results[f"{name}:{'cold' if cold else 'warm'}"] = {
            "baseline_median_ms": st.median(x[0] for x in a)/1e6,
            "candidate_median_ms": st.median(x[0] for x in c)/1e6,
            "baseline_p95_ms": st.median(x[1] for x in a)/1e6,
            "candidate_p95_ms": st.median(x[1] for x in c)/1e6,
            "paired_speedup": st.median(pair), "all_pairs": pair,
        }
for c in cases.values():
    c["raw"] = {v: sorted(set(hashes)) for v,hashes in c["raw"].items()}
print(json.dumps({"exact_ordered_mesh_atlas_rgba": True, "order": order, "cases": cases,
                  "bandwidth_payload_gb_s": bandwidth, "results": results}, indent=2))
