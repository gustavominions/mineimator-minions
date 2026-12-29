import argparse
import json
from pathlib import Path
import statistics

parser=argparse.ArgumentParser()
parser.add_argument("root",type=Path)
args=parser.parse_args()
summary={}
for width in (4,8):
    fixture=json.loads((args.root/f"fixture-{width}.json").read_text())
    assert fixture["chunks"]==width*width and fixture["compression"]=="zlib"
    runs={}
    for r in ("baseline-1","candidate-1","candidate-2","baseline-2"):
        rows=[json.loads(line.removeprefix("WORLD_BENCH ")) for line in
              (args.root/f"{width}-{r}/samples.jsonl").read_text().splitlines()]
        assert len(rows)==3 and [v["sample"] for v in rows]==list(range(3))
        assert all(v["chunks"]==fixture["chunks"] and v["fixture_sha256"]==fixture["sha256"] for v in rows)
        for v in rows:
            v["cpu_pipeline_ms"]=v["load_ms"]+v["merge_ms"]
            assert all(v[k]>=0 for k in ("file_and_records_ms","decode_parse_ms","first_mesh_ms","load_ms","merge_ms"))
        runs[r]=rows
    all_rows=[v for rows in runs.values() for v in rows]
    assert len({v["omp_max_threads"] for v in all_rows})==1
    reference=[all_rows[0]["opaque"],all_rows[0]["transparent"]]
    assert all([v["opaque"],v["transparent"]]==reference for v in all_rows),"mesh parity mismatch"
    keys=("file_and_records_ms","decode_parse_ms","first_mesh_ms","load_ms","merge_ms","cpu_pipeline_ms")
    process_medians={r:{k:statistics.median(v[k] for v in rows) for k in keys} for r,rows in runs.items()}
    paths={name:{k:statistics.median(v[k] for r,rows in runs.items() if r.startswith(name) for v in rows)
                 for k in keys} for name in ("baseline","candidate")}
    ratios={k:paths["baseline"][k]/paths["candidate"][k] for k in keys if paths["candidate"][k]>0}
    summary[str(width)]={"fixture":fixture,"mesh_opaque":reference[0],"mesh_transparent":reference[1],
                         "omp_max_threads":all_rows[0]["omp_max_threads"],
                         "median_ms":paths,"process_medians_ms":process_medians,"speedup":ratios,
                         "chunks_per_second":{k:1000*fixture["chunks"]/v["cpu_pipeline_ms"] for k,v in paths.items()}}
print(json.dumps(summary,indent=2))
