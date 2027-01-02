import argparse
import json
import re
import statistics
from pathlib import Path

parser=argparse.ArgumentParser()
parser.add_argument("log",type=Path)
parser.add_argument("report",type=Path)
opts=parser.parse_args()
pattern=re.compile(r"ITEM_SLOT_LOAD mode=(legacy|indexed) queries=(\d+) names=(\d+) ns=(\d+) valid=(\d+) indexed_names=(\d+) file=slot-(legacy|indexed)-(small|large)-(\d+)\.miproject")
rows={}
for match in pattern.finditer(opts.log.read_text(encoding="utf-8",errors="replace")):
    mode,queries,names,ns,valid,indexed,filename_mode,case,index=match.groups()
    assert mode==filename_mode
    key=case,int(index)
    assert key not in rows,key
    rows[key]={"mode":mode,"queries":int(queries),"names":int(names),"ns":int(ns),
                "valid":int(valid),"indexed_names":int(indexed)}
full=json.loads(opts.report.read_text(encoding="utf-8"))
result=[]
for case in full:
    label=case["case"]
    native=[rows[label,i] for i in range(8)]
    assert len({r["queries"] for r in native})==1 and len({r["names"] for r in native})==1
    assert all(r["valid"]==1 and r["names"]>100 and r["queries"]>=case["keys"] for r in native)
    assert all((r["indexed_names"]>0 if r["mode"]=="indexed" else r["indexed_names"]==0) for r in native)
    result.append({"case":label,"keys":case["keys"],"query_count":native[0]["queries"],
        "inventory_names":native[0]["names"],"unique_index_names":max(r["indexed_names"] for r in native),
        "legacy_slot_ns":[r["ns"] for r in native if r["mode"]=="legacy"],
        "indexed_slot_ns":[r["ns"] for r in native if r["mode"]=="indexed"],
        "legacy_full_ns":[r["full_ns"] for r in case["timings"] if r["mode"]=="legacy"],
        "indexed_full_ns":[r["full_ns"] for r in case["timings"] if r["mode"]=="indexed"]})
for r in result:
    for metric in ("slot","full"):
        r["legacy_"+metric+"_median_ns"]=statistics.median(r["legacy_"+metric+"_ns"])
        r["indexed_"+metric+"_median_ns"]=statistics.median(r["indexed_"+metric+"_ns"])
        r[metric+"_ratio"]=r["legacy_"+metric+"_median_ns"]/r["indexed_"+metric+"_median_ns"]
    print("ITEM_SLOT_BENCH_RESULT",json.dumps(r,sort_keys=True),flush=True)
assert len(rows)==16,rows
