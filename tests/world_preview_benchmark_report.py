import argparse
import hashlib
import json
from pathlib import Path

parser=argparse.ArgumentParser()
parser.add_argument("root",type=Path)
root=parser.parse_args().root
fixture=json.loads((root/"fixture-4.json").read_text())
assert fixture["chunks"]==16 and fixture["compression"]=="zlib"
results={}
for name in ("baseline-cold","baseline-warm","candidate-cold","candidate-warm"):
    folder=root/name
    rows=[json.loads(l.removeprefix("WORLD_BENCH ")) for l in (folder/"samples.jsonl").read_text().splitlines()]
    assert len(rows)==1
    row=rows[0]
    assert row["pack_cache_loaded"] is name.endswith("warm") and row["fixture_sha256"]==fixture["sha256"] and row["chunks"]==16
    details=[json.loads(l.removeprefix("WORLD_BENCH_DETAIL ")) for l in (folder/"editor.log").read_text().splitlines() if l.startswith("WORLD_BENCH_DETAIL ")]
    assert len(details)==1 and len(details[0]["chunks"])==16
    d=details[0]
    out={k:d[k] for k in ("plains","atlas_colors","atlas_sha256","styles")}
    out["raw"]={k:row[k] for k in ("opaque","transparent")}
    for layer in ("opaque","transparent"):
        out[layer]={k:hashlib.sha256("".join(c[layer][k] for c in d["chunks"]).encode("ascii")).hexdigest()
                    for k in ("expanded_positions","expanded_lights","expanded_rgba_light")}
    results[name]=out
    print("WORLD_CACHE_REGRESSION "+name+" "+json.dumps(out,sort_keys=True),flush=True)
assert results["baseline-cold"] != results["baseline-warm"], "baseline cache color divergence did not reproduce"
assert results["baseline-cold"] == results["candidate-cold"], "candidate cold path differs"
assert results["candidate-cold"] == results["candidate-warm"], "candidate cache colors or meshes still differ"
print(json.dumps({"cache_color_regression":"passed","fixture":fixture},indent=2))
