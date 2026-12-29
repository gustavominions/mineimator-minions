import json
import statistics
import sys
from pathlib import Path

assert len(sys.argv) == 5
runs = [json.loads(Path(path).read_text()) for path in sys.argv[1:]]
assert [r["variant"] for r in runs] == ["baseline", "instance", "instance", "baseline"]
assert len({r["revision"] for r in runs}) == 1
keys = [("below", "standard"), ("below", "realistic"), ("side", "standard"), ("side", "realistic"),
        ("above", "standard"), ("above", "realistic"), ("off", "standard"), ("off", "realistic")]
for r in runs:
    assert [(v["environment_condition"], v["renderer"]) for v in r["results"]] == keys

counters = ("cloud_native_requests", "cloud_native_rejected", "cloud_native_draws", "cloud_native_triangles")
changed = False
report = []
for i, key in enumerate(keys):
    cases = [r["results"][i] for r in runs]
    assert len({c["png_sha256"] for c in cases}) == 1, key
    samples = [c["samples"] for c in cases]
    modes = samples[0][0]["gbuffer_world_profile"].keys()
    for mode in modes:
        for counter in counters:
            values = {s["gbuffer_world_profile"][mode][counter] for group in samples for s in group}
            assert len(values) == 1, (key, mode, counter, values)
        baseline = [s["gbuffer_world_profile"][mode] for j in (0, 3) for s in samples[j]]
        candidate = [s["gbuffer_world_profile"][mode] for j in (1, 2) for s in samples[j]]
        if baseline[0]["cloud_native_merged"] > 0:
            assert all(v["cloud_native_merged"] == 0 for v in candidate), (key, mode)
            assert all(v["cloud_native_instanced"] > baseline[0]["cloud_native_instanced"] for v in candidate), (key, mode)
            changed = True
    def med(indices, field):
        return statistics.median(s[field] for j in indices for s in samples[j])
    report.append({"condition": key[0], "renderer": key[1], "png_sha256": cases[0]["png_sha256"],
                   "render_ms_baseline": med((0, 3), "render_ms"), "render_ms_instance": med((1, 2), "render_ms"),
                   "gbuffer_ms_baseline": med((0, 3), "gbuffer_ms"), "gbuffer_ms_instance": med((1, 2), "gbuffer_ms")})
assert changed, "no merged cloud batch was replaced, experiment was not exercised"
print(json.dumps(report, indent=2))
