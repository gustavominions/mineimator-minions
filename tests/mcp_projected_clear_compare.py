import argparse
import json
from pathlib import Path
import statistics

parser = argparse.ArgumentParser()
parser.add_argument("clear1",type=Path)
parser.add_argument("reuse1",type=Path)
parser.add_argument("reuse2",type=Path)
parser.add_argument("clear2",type=Path)
parser.add_argument("--output",required=True,type=Path)
opts = parser.parse_args()
runs = [json.loads(p.read_text(encoding="utf-8")) for p in (opts.clear1,opts.reuse1,opts.reuse2,opts.clear2)]
assert [r["mode"] for r in runs] == ["clear","reuse","reuse","clear"]
assert len({r["groups"] for r in runs}) == 1
assert all(set(r["results"]) == {"shadowless","mixed"} for r in runs)
report = {"exact_png":True,"groups":runs[0]["groups"],"results":{}}
exercised = 0
for phase in ("shadowless","mixed"):
    report["results"][phase] = {}
    for renderer in ("standard","realistic"):
        cases = [r["results"][phase][renderer] for r in runs]
        expected = cases[0]["png_sha256"]
        assert all(c["png_sha256"] == expected and len(c["groups"]) == report["groups"] for c in cases)
        by_group = []
        for group in range(report["groups"]):
            records = [c["groups"][group]["renders"] for c in cases]
            assert all(len(rows)==2 for rows in records)
            for i in range(2):
                clear = [rows[i]["projected_clear"] for rows in records]
                assert all(rows[i]["png_sha256"] == expected for rows in records)
                invariant = {k:clear[0][k] for k in ("requests","shadowless","safe","reusable","requested_color_bytes")}
                assert all({k:x[k] for k in invariant} == invariant for x in clear), (phase,renderer,group,clear)
                assert clear[0]["skipped"] == clear[3]["skipped"] == 0
                assert clear[1]["skipped"] == clear[2]["skipped"] == invariant["reusable"]
                assert invariant["requests"] > 0 and invariant["shadowless"] > 0
                assert clear[0]["color_fill_bytes"] == clear[3]["color_fill_bytes"] == invariant["requested_color_bytes"]
                assert clear[1]["color_fill_bytes"] == clear[2]["color_fill_bytes"]
                if invariant["reusable"]:
                    assert clear[0]["color_fill_bytes"] > clear[1]["color_fill_bytes"]
                    assert (clear[0]["color_fill_bytes"]-clear[1]["color_fill_bytes"]) % invariant["reusable"] == 0
                    exercised += invariant["reusable"]
                else:
                    assert clear[0]["color_fill_bytes"] == clear[1]["color_fill_bytes"]
                by_group.append(invariant)
        def stat(c,field):
            if field == "wall_ms":
                return statistics.median(g[field] for g in c["groups"])
            if field == "clear_cpu_ms":
                return statistics.median(sum(r["projected_clear"]["cpu_ms"] for r in g["renders"]) for g in c["groups"])
            return statistics.median(sum(r[field] for r in g["renders"]) for g in c["groups"])
        metrics = {}
        for field in ("render_ms","preview_ms","shadows_ms","clear_cpu_ms","wall_ms"):
            values = [stat(c,field) for c in cases]
            original = statistics.median((values[0],values[3]))
            candidate = statistics.median((values[1],values[2]))
            metrics[field] = {"clear":original,"reuse":candidate,"paired_ms":values,
                              "paired_speedups":[values[0]/values[1],values[3]/values[2]],
                              "speedup":original/candidate}
        report["results"][phase][renderer] = {
            "png_sha256":expected,"counts":by_group,"metrics":metrics,
            "sample_color_bytes":[sum(r["projected_clear"]["color_fill_bytes"] for r in c["groups"][0]["renders"]) for c in cases]}
assert exercised > 0, "no projected map color clear was skipped; candidate not exercised"
assert report["results"]["shadowless"]["standard"]["counts"][0]["reusable"] > 0
assert report["results"]["mixed"]["standard"]["counts"][0]["reusable"] < report["results"]["shadowless"]["standard"]["counts"][0]["reusable"]
report["actual_skipped_per_reuse_run"] = exercised
opts.output.write_text(json.dumps(report,indent=2,sort_keys=True),encoding="utf-8")
print(json.dumps(report,indent=2,sort_keys=True))
