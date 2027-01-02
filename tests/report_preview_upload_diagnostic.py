from pathlib import Path
from statistics import median
import hashlib
import json
import re
import sys

def require(ok,msg):
    if not ok:
        raise SystemExit(msg)

lines=Path(sys.argv[1]).read_text(encoding="utf-8",errors="replace").splitlines()
cases=("terrain","dense","mixed")
passes={name:{} for name in cases}
results={}
for line in lines:
    if line.startswith("PREVIEW_UPLOAD_PASS "):
        m=re.fullmatch(r"PREVIEW_UPLOAD_PASS (\w+) pass=(\d+) generated=(\d+) changed=(\d+) total=(\d+) delta=(\d+) uploaded=(\d+) load_ns=(\d+) mesh_ns=(\d+) submit_ns=(\d+) completion_ns=(\d+) raw_prefix=1 gpu_readback=1 pixels=1",line)
        require(m is not None,"invalid upload pass")
        name,*numbers=m.groups()
        n,generated,changed,total,delta,uploaded,load,mesh,submit,completion=map(int,numbers)
        require(name in cases and n not in passes[name] and n in range(5),"duplicate or unknown upload pass")
        require(generated==(1,2,3,6,9)[n] and 1<=changed<=2 and total>=uploaded>=delta>0,"invalid upload inventory")
        require(load>0 and mesh>0 and submit>0 and completion>0,"invalid measured timings")
        passes[name][n]={"generated_modes":generated,"changed_meshes":changed,"total_bytes":total,"new_bytes":delta,"uploaded_bytes":uploaded,
                         "load_ms":load/1e6,"mesh_ms":mesh/1e6,"cpu_submit_ms":submit/1e6,"completion_wait_ms":completion/1e6}
    elif line.startswith("PREVIEW_UPLOAD_RESULT "):
        m=re.fullmatch(r"PREVIEW_UPLOAD_RESULT (\w+) final=(\d+) unique=(\d+) uploaded=(\d+) source=1 final_free=1 nochange=1 source_sha=([0-9a-f]{64}) geometry_sha=([0-9a-f]{64})",line)
        require(m is not None,"invalid upload result")
        name,final,unique,uploaded,source,geometry=m.groups()
        require(name in cases and name not in results,"duplicate or unknown upload result")
        final,unique,uploaded=map(int,(final,unique,uploaded))
        require(final==unique and uploaded>=unique>0,"invalid final upload counts")
        results[name]={"final_bytes":final,"unique_bytes":unique,"uploaded_bytes":uploaded,
                       "excess_bytes":uploaded-unique,"upload_amplification":uploaded/unique,"source_sha":source,"geometry_sha":geometry}
require(lines.count("PREVIEW_UPLOAD_DONE exact=1")==1 and set(results)==set(cases),"missing native results")
root=Path(sys.argv[2])
for name in cases:
    require(set(passes[name])==set(range(5)),"missing native passes")
    prior=0
    for n in range(5):
        p=passes[name][n]
        require(prior+p["new_bytes"]==p["total_bytes"],"raw append inventory differs")
        prior=p["total_bytes"]
    require(prior==results[name]["final_bytes"] and sum(p["uploaded_bytes"] for p in passes[name].values())==results[name]["uploaded_bytes"],"native totals differ")
    dirs=list(root.glob(f"preview-upload-{name}-*"))
    require(len(dirs)==1,"missing native artifact directory")
    pngs={}
    for n in range(5):
        a=(dirs[0]/f"preview-{n}-a.png").read_bytes()
        b=(dirs[0]/f"preview-{n}-b.png").read_bytes()
        require(a==b and a.startswith(b"\x89PNG\r\n\x1a\n"),"actual preview PNG artifact differs")
        if n==0:require(a!=(dirs[0]/"preview-0-empty.png").read_bytes(),"blank preview control missing")
        pngs[n]=hashlib.sha256(a).hexdigest()
    paths=[dirs[0]/"level.dat"]+[dirs[0]/"dimensions/minecraft/overworld/region"/f"r.{x}.{z}.mca" for x,z in ((0,0),(1,0),(-1,0),(0,1),(0,-1))]
    digest=hashlib.sha256()
    for path in paths:digest.update(path.read_bytes())
    require(digest.hexdigest()==results[name]["source_sha"],"archived source bytes differ")
    results[name]["passes"]=passes[name]
    results[name]["png_sha"]=pngs
    results[name]["cpu_submit_total_ms"]=sum(x["cpu_submit_ms"] for x in passes[name].values())
    results[name]["completion_wait_total_ms"]=sum(x["completion_wait_ms"] for x in passes[name].values())
print(json.dumps({"cases":results,"timing_contract":"cpu submit wall and post-submit completion wait wall; not device timestamp or hardware GPU throughput"},indent=2))
