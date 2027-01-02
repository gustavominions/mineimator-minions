from pathlib import Path
import hashlib
import json
from statistics import median
import sys

def require(ok,message):
    if not ok:raise SystemExit(message)

root=Path(sys.argv[1])
runs={}
for path in root.glob("native-world-preview-mesh*"):
    if not (path/"label.txt").is_file():continue
    key=(path/"label.txt").read_text(encoding="ascii").strip()
    require(key not in runs,"duplicate process label")
    data=json.loads((path/"summary.json").read_text(encoding="utf-8-sig"))
    dirs=[p for p in path.rglob("preview-mesh-*") if p.is_dir() and (p/"level.dat").is_file()]
    require(len(dirs)==1,"missing process archive")
    d=dirs[0]
    png=sorted(d.glob("preview-*.png"))
    require(len(png)==8 and (d/"empty.png").is_file(),"missing process images")
    hashes={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in png}
    require(len(set(hashes.values()))==1 and hashlib.sha256((d/"empty.png").read_bytes()).hexdigest() not in hashes.values(),"preview image parity/positive control failed")
    source=[d/"level.dat"]+sorted(d.rglob("r.0.0.mca"))
    require(len(source)==2,"missing process source")
    archive={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in source}
    parity={"cases":{k:v["sha"] for k,v in data["cases"]["B"].items()},"geometry":data["gate_digests"],
            "regions":{k:(v["vertices"],v["indices"],v["source"],v["geometry"]) for k,v in data["paged_regions"].items()},"exports":{v["canonical_sha"] for v in data["typed_exports"].values()},"images":hashes,"source":archive}
    runs[key]=(data,parity)
labels=["A0","B1","B2","A3","B4","A5","A6","B7"]
serial=["A8","B9"]
require(set(runs)==set(labels+serial),"missing independent native processes")
reference=runs[labels[0]][1]
for key in labels+serial:require(runs[key][1]==reference,"cross-binary exact parity failed: "+key)
for key in labels:require(runs[key][0]["openmp"]["maximum"]==4,"four worker control failed")
for key in serial:require(runs[key][0]["openmp"]["maximum"]==1,"serial control failed")
results={}
for case in runs[labels[0]][0]["cases"]["B"]:
    results[case]={}
    for mode in ("warm","cold"):
        samples=[]
        for key in labels:
            r=runs[key][0]["cases"]["B"][case][mode]
            samples.append(median(r["a_ms"]+r["b_ms"]))
        pairs=[]
        for i in (0,4):
            a=[samples[j] for j in range(i,i+4) if labels[j][0]=="A"]
            b=[samples[j] for j in range(i,i+4) if labels[j][0]=="B"]
            pairs.append(sum(a)/sum(b))
        results[case][mode]={"process_medians_ms":samples,"paired_speedup":pairs,"median_pair_speedup":median(pairs)}
for name in results:
    for mode in ("warm","cold"):
        results[name][mode]["capacity_bytes"]=[runs[key][0]["cases"]["B"][name][mode]["capacity_bytes"] for key in labels]
        results[name][mode]["used_pages"]=[runs[key][0]["cases"]["B"][name][mode]["used_pages"] for key in labels]
region_results={}
for name in ("terrain","dense","checker","mixed","sparse","uniform","full_uniform","spread_checker","spread_mixed","weighted"):
    region_results[name]={}
    for metric in ("load_ms","aggregate_ms","total_ms","capacity_bytes","used_pages"):
        samples=[runs[key][0]["paged_regions"][name][metric] for key in labels]
        ratios=[]
        for i in (0,4):
            a=[samples[j] for j in range(i,i+4) if labels[j][0]=="A"]
            b=[samples[j] for j in range(i,i+4) if labels[j][0]=="B"]
            ratios.append(sum(a)/sum(b))
        region_results[name][metric]={"process_values":samples,"paired_baseline_over_candidate":ratios,"median_ratio":median(ratios)}
print(json.dumps({"serial_controls":{key:{"openmp":runs[key][0]["openmp"],"regions":runs[key][0]["paged_regions"]} for key in serial},"compiler_teams":{key:runs[key][0]["openmp"] for key in labels},"sequence":labels,"exact_processes":len(runs),"case_digests":reference["cases"],"geometry_digests":reference["geometry"],"typed_export_digest":sorted(reference["exports"]),"actual_preview":reference["images"],"source":reference["source"],"cases":results,"actual_regions":region_results},indent=2))
