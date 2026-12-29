import argparse
import json
from pathlib import Path
import statistics
import sys
import hashlib

parser=argparse.ArgumentParser()
parser.add_argument("root",type=Path)
args=parser.parse_args()
summary={}
parity_errors=[]
for width in (4,8):
    fixture=json.loads((args.root/f"fixture-{width}.json").read_text())
    assert fixture["chunks"]==width*width and fixture["compression"]=="zlib"
    runs={}
    for r in ("baseline-1","candidate-1","candidate-2","baseline-2"):
        rows=[json.loads(line.removeprefix("WORLD_BENCH ")) for line in
              (args.root/f"{width}-{r}/samples.jsonl").read_text().splitlines()]
        assert len(rows)==3 and [v["sample"] for v in rows]==list(range(3))
        assert all(v["pack_cache_loaded"] is True for v in rows)
        assert all(v["chunks"]==fixture["chunks"] and v["fixture_sha256"]==fixture["sha256"] for v in rows)
        for v in rows:
            v["cpu_pipeline_ms"]=v["load_ms"]+v["merge_ms"]
            assert all(v[k]>=0 for k in ("file_and_records_ms","decode_parse_ms","first_mesh_ms","load_ms","merge_ms"))
        runs[r]=rows
    all_rows=[v for rows in runs.values() for v in rows]
    assert len({v["omp_max_threads"] for v in all_rows})==1
    allocated_sections={}
    section_sizes=set()
    expanded_digests=[]
    for r in runs:
        details=[json.loads(line.removeprefix("WORLD_BENCH_DETAIL ")) for line in
                 (args.root/f"{width}-{r}/editor.log").read_text().splitlines()
                 if line.startswith("WORLD_BENCH_DETAIL ")]
        assert len(details)==1
        d=details[0]
        assert len(d["chunks"])==width*width
        allocated_sections[r]=sum(c["allocated_sections"] for c in d["chunks"])
        section_sizes.add(d["section_size_bytes"])
        expected=fixture["chunks"]*25 if r.startswith("baseline") else fixture["sections"]+fixture["chunks"]
        assert allocated_sections[r]==expected, (r, allocated_sections[r], expected)
        out={"width":width,"round":r,"plains":d["plains"],"atlas_colors":d["atlas_colors"],"styles":d["styles"],"allocated_sections":allocated_sections[r]}
        for layer in ("opaque","transparent"):
            chunks=[c[layer] for c in d["chunks"]]
            out[layer]={k:sum(c[k] for c in chunks) for k in ("vertices","indices","high_atlas_vertices")}
            for k in ("expanded_positions","expanded_lights","expanded_rgba_light"):
                out[layer][k]=hashlib.sha256("".join(c[k] for c in chunks).encode("ascii")).hexdigest()
        expanded_digests.append(tuple(out[layer][k] for layer in ("opaque","transparent") for k in ("expanded_positions","expanded_lights","expanded_rgba_light")))
        print("WORLD_BENCH_DETAIL_SUMMARY "+json.dumps(out,sort_keys=True),file=sys.stderr)
    reference=[all_rows[0]["opaque"],all_rows[0]["transparent"]]
    if not all([v["opaque"],v["transparent"]]==reference for v in all_rows) or len(set(expanded_digests))!=1:
        parity_errors.append(width*width)
        continue
    keys=("file_and_records_ms","decode_parse_ms","first_mesh_ms","load_ms","merge_ms","cpu_pipeline_ms")
    process_medians={r:{k:statistics.median(v[k] for v in rows) for k in keys} for r,rows in runs.items()}
    paths={name:{k:statistics.median(v[k] for r,rows in runs.items() if r.startswith(name) for v in rows)
                 for k in keys} for name in ("baseline","candidate")}
    ratios={k:paths["baseline"][k]/paths["candidate"][k] for k in keys if paths["candidate"][k]>0}
    assert len(section_sizes)==1 and next(iter(section_sizes))>0
    summary[str(width)]={"allocated_sections":allocated_sections,"section_size_bytes":next(iter(section_sizes)),"section_allocations_eliminated":fixture["chunks"]*24-fixture["sections"],"pack_cache":"warmed separately for both builds","common_vertex_key_bits":32,"fixture":fixture,"mesh_opaque":reference[0],"mesh_transparent":reference[1],
                         "omp_max_threads":all_rows[0]["omp_max_threads"],
                         "median_ms":paths,"process_medians_ms":process_medians,"speedup":ratios,
                         "chunks_per_second":{k:1000*fixture["chunks"]/v["cpu_pipeline_ms"] for k,v in paths.items()}}
assert not parity_errors, f"mesh parity mismatch: {parity_errors}"
print(json.dumps(summary,indent=2))
