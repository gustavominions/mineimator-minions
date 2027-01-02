from pathlib import Path
from statistics import median
import hashlib
import json
import re
import sys

def require(ok,msg):
    if not ok:raise SystemExit(msg)

lines=Path(sys.argv[1]).read_text(encoding="utf-8",errors="replace").splitlines()
cases=("tiny","terrain","dense","mixed")
passes={}
results={}
draws={}
merges={}
fields=("generated","changed","total","delta","baseline_upload","cpu_upload","gpu_copy","allocated","retained","peak","padding","cpu_allocated","cpu_retained","cpu_peak","cpu_zero","cpu_calls","cpu_risk","load_ns","mesh_ns","submit_ns","completion_ns")
for line in lines:
    if line.startswith("PREVIEW_UPLOAD_PASS "):
        m=re.fullmatch(r"PREVIEW_UPLOAD_PASS (\w+) batched=(\d+) compare=(\d+) sample=(\d+) variant=(\d+) pass=(\d+) generated=(\d+) changed=(\d+) total=(\d+) delta=(\d+) baseline_upload=(\d+) cpu_upload=(\d+) gpu_copy=(\d+) allocated=(\d+) retained=(\d+) peak=(\d+) padding=(\d+) cpu_allocated=(\d+) cpu_retained=(\d+) cpu_peak=(\d+) cpu_zero=(\d+) cpu_calls=(\d+) cpu_risk=(\d+) load_ns=(\d+) mesh_ns=(\d+) submit_ns=(\d+) completion_ns=(\d+) raw=1 gpu_readback=1 pixels=1",line)
        require(m is not None,"invalid upload pass")
        name,*nums=m.groups()
        batched,compare,sample,variant,n,*values=map(int,nums)
        require(name in cases and batched in (0,1) and compare in ((3,) if batched else (2,3)) and sample<(24 if batched else 16) and n<(1 if batched else 5),"invalid pass schedule")
        kind={"tiny":1,"terrain":1,"dense":0,"mixed":4}[name]
        require(variant==(compare if (sample%4 in (1,2))!=bool((sample//4+batched+kind)&1) else 0),"non-balanced ABBA/BAAB upload schedule")
        key=name,batched,compare,sample
        row=passes.setdefault(key,{})
        require(n not in row,"duplicate upload pass")
        v=dict(zip(fields,values))
        require(v["generated"]==(9 if batched else (1,2,3,6,9)[n]) and 1<=v["changed"]<=2 and v["total"]>=v["baseline_upload"]>=v["delta"]>0,"invalid upload inventory")
        require(v["cpu_upload"]+v["gpu_copy"]==(v["delta"] if variant and not batched and n<4 else v["baseline_upload"]) and v["retained"]>=v["total"] and v["peak"]>=v["retained"],"wrong actual CPU upload/capacity")
        require(all(v[x]>0 for x in ("load_ns","mesh_ns","submit_ns","completion_ns")),"invalid measured timings")
        require(v["cpu_peak"]>=v["cpu_retained"],"wrong CPU capacity")
        if variant==0 or batched or n==0:require(v["padding"]==v["cpu_zero"]==0 and v["cpu_retained"]==v["total"],"wrong exact CPU storage")
        require(v["padding"]==v["cpu_zero"]==0 and v["retained"]==v["total"],"wrong exact GPU storage")
        if batched:require(v["retained"]==v["total"],"wrong complete upload storage")
        if n==0:require(v["cpu_upload"]==v["total"]+v["padding"] and v["allocated"]==v["retained"] and v["gpu_copy"]==0,"wrong initial upload")
        
        row[n]=v
    elif line.startswith("PREVIEW_UPLOAD_MERGE "):
        m=re.fullmatch(r"PREVIEW_UPLOAD_MERGE (\w+) batched=(\d+) compare=(\d+) sample=(\d+) variant=(\d+) pass=(\d+) missing=(\d+) bytes=(\d+) ns=(\d+)",line)
        require(m is not None,"invalid preview merge measurement")
        name,*values=m.groups()
        batched,compare,sample,variant,n,missing,size,ns=map(int,values)
        key=name,batched,compare,sample,n
        require(key not in merges and (size>0)==(ns>0),"missing/duplicate merge measurement")
        merges[key]=(missing,size,ns)
    elif line.startswith("PREVIEW_UPLOAD_DRAW "):
        m=re.fullmatch(r"PREVIEW_UPLOAD_DRAW (\w+) batched=(\d+) compare=(\d+) sample=(\d+) variant=(\d+) pass=(\d+) draw_ns=(\d+) drawable_segments=(\d+)",line)
        require(m is not None,"invalid preview draws")
        name,*values=m.groups()
        batched,compare,sample,variant,n,ns,segments=map(int,values)
        key=name,batched,compare,sample,n
        require(key not in draws and ns>0 and segments>0,"missing/duplicate draw measurement")
        draws[key]=(ns,segments)
    elif line.startswith("PREVIEW_UPLOAD_RESULT "):
        m=re.fullmatch(r"PREVIEW_UPLOAD_RESULT (\w+) batched=(\d+) compare=(\d+) sample=(\d+) variant=(\d+) final=(\d+) unique=(\d+) cpu_upload=(\d+) gpu_copy=(\d+) allocated=(\d+) retained=(\d+) peak=(\d+) padding=(\d+) cpu_allocated=(\d+) cpu_peak=(\d+) cpu_zero=(\d+) cpu_calls=(\d+) cpu_risk=(\d+) source=1 final_free=1 nochange=1 source_sha=([0-9a-f]{64}) geometry_sha=([0-9a-f]{64})",line)
        require(m is not None,"invalid upload result")
        name,*values,source,geometry=m.groups()
        batched,compare,sample,variant,final,unique,cpu,gpu,allocated,retained,peak,padding,cpu_allocated,cpu_peak,cpu_zero,cpu_calls,cpu_risk=map(int,values)
        key=name,batched,compare,sample
        kind={"tiny":1,"terrain":1,"dense":0,"mixed":4}[name]
        require(variant==(compare if (sample%4 in (1,2))!=bool((sample//4+batched+kind)&1) else 0),"wrong result schedule")
        require(key not in results and final==unique>0 and cpu>=unique and retained>=final,"wrong upload result")
        results[key]={"variant":variant,"final":final,"unique":unique,"cpu_upload":cpu,"gpu_copy":gpu,
                      "allocated":allocated,"retained":retained,"peak":peak,"padding":padding,"cpu_allocated":cpu_allocated,"cpu_peak":cpu_peak,"cpu_zero":cpu_zero,"cpu_calls":cpu_calls,"cpu_risk":cpu_risk,"source_sha":source,"geometry_sha":geometry}

expected={(name,batched,compare,sample) for name in cases for batched in (0,1) for compare in ((3,) if batched else (2,3)) for sample in range(24 if batched else 16)}
require(lines.count("PREVIEW_UPLOAD_DONE exact=1")==1 and set(results)==expected and set(passes)==expected,"missing native pass/result")
root=Path(sys.argv[2]);output={}
for name in cases:
    dirs=list(root.glob(f"preview-upload-{name}-*"))
    require(len(dirs)==1,"missing native artifact directory")
    d=dirs[0]
    paths=[d/"level.dat"]+[d/"dimensions/minecraft/overworld/region"/f"r.{x}.{z}.mca" for x,z in ((0,0),(1,0),(-1,0),(0,1),(0,-1))]
    digest=hashlib.sha256()
    for path in paths:digest.update(path.read_bytes())
    source=digest.hexdigest();output[name]={}
    for batched in (0,1):
        n=24 if batched else 16
        output[name][str(batched)]={}
        ref_png={}
        ref_geo=None
        for compare in ((3,) if batched else (2,3)):
            rows=[]
            for sample in range(n):
                key=name,batched,compare,sample
                p=passes[key];r=results[key]
                require(set(p)==set(range(1 if batched else 5)),"missing actual pass")
                for i,v in p.items():
                    v["draw_ns"],v["drawable_segments"]=draws[name,batched,compare,sample,i]
                    v["cpu_missing"],v["merge_bytes"],v["merge_ns"]=merges[name,batched,compare,sample,i]
                    require(v["cpu_retained"]+v["cpu_missing"]==v["total"] and v["gpu_copy"]==(v["cpu_missing"] if r["variant"]==3 and not batched and i==4 else 0),"wrong GPU/CPU split inventory")
                    require(v["merge_bytes"]==(v["total"]-v["delta"]-v["cpu_missing"] if r["variant"] and not batched and i==4 else 0),"wrong final merge bytes")
                previous=0
                for i,v in p.items():
                    require(previous+v["delta"]==v["total"],"append inventory changed")
                    previous=v["total"]
                    a=(d/f"preview-{batched}-{compare}-{sample}-{i}-a.png").read_bytes()
                    b=(d/f"preview-{batched}-{compare}-{sample}-{i}-b.png").read_bytes()
                    require(a==b and a.startswith(b"\x89PNG\r\n\x1a\n"),"repeat actual PNG differs")
                    if i in ref_png:require(ref_png[i]==a,"actual A/B PNG file differs")
                    else:ref_png[i]=a
                    if i==0 and compare==(3 if batched else 2) and sample==0:
                        require(a!=(d/f"preview-{batched}-{compare}-{sample}-{i}-empty.png").read_bytes(),"blank control missing")
                require(r["source_sha"]==source,"archived source bytes differ")
                if ref_geo is None:ref_geo=r["geometry_sha"]
                else:require(r["geometry_sha"]==ref_geo,"final exact geometry differs")
                require(previous==r["final"] and sum(v["cpu_upload"] for v in p.values())==r["cpu_upload"] and sum(v["gpu_copy"] for v in p.values())==r["gpu_copy"] and
                        sum(v["allocated"] for v in p.values())==r["allocated"] and p[max(p)]["retained"]==r["retained"] and max(v["peak"] for v in p.values())==r["peak"] and max(v["cpu_peak"] for v in p.values())==r["cpu_peak"] and all(sum(v[k] for v in p.values())==r[k] for k in ("padding","cpu_allocated","cpu_zero","cpu_calls","cpu_risk")),"actual totals differ")
                rows.append({**r,"passes":p,"cpu_submit_ms":sum(v["submit_ns"] for v in p.values())/1e6,
                             "completion_wait_ms":sum(v["completion_ns"] for v in p.values())/1e6,"mesh_ms":sum(v["mesh_ns"] for v in p.values())/1e6})
            total=lambda x:x["mesh_ms"]+x["cpu_submit_ms"]+x["completion_wait_ms"]
            first=lambda x:sum(x["passes"][0][k] for k in ("mesh_ns","submit_ns","completion_ns"))/1e6
            load=lambda x:sum(v["load_ns"] for v in x["passes"].values())/1e6
            paired=lambda f:[sum(f(x) for x in rows[i:i+4] if x["variant"]==0)/sum(f(x) for x in rows[i:i+4] if x["variant"]==compare) for i in range(0,n,4)]
            pairs=paired(total)
            summary={}
            for variant in (0,compare):
                selected=[x for x in rows if x["variant"]==variant]
                summary[str(variant)]={k:median(x[k] for x in selected) for k in ("mesh_ms","cpu_submit_ms","completion_wait_ms","cpu_upload","gpu_copy","allocated","retained","peak","final","unique","padding","cpu_allocated","cpu_peak","cpu_zero","cpu_calls","cpu_risk")}
                summary[str(variant)]["combined_ms"]=median(total(x) for x in selected)
                summary[str(variant)]["combined_p95_ms"]=sorted(total(x) for x in selected)[(95*len(selected)+99)//100-1]
                summary[str(variant)]["first_ms"]=median(first(x) for x in selected)
                summary[str(variant)]["first_p95_ms"]=sorted(first(x) for x in selected)[(95*len(selected)+99)//100-1]
                summary[str(variant)]["load_ms"]=median(load(x) for x in selected)
                summary[str(variant)]["merge_bytes"]=median(sum(v["merge_bytes"] for v in x["passes"].values()) for x in selected)
                summary[str(variant)]["merge_ns"]=median(sum(v["merge_ns"] for v in x["passes"].values()) for x in selected)
                summary[str(variant)]["draw_ms_per_frame"]=[median(x["passes"][i]["draw_ns"]/3e6 for x in selected) for i in range(1 if batched else 5)]
                summary[str(variant)]["drawable_segments"]=[median(x["passes"][i]["drawable_segments"] for x in selected) for i in range(1 if batched else 5)]
                summary[str(variant)]["load_combined_ms"]=median(load(x)+total(x) for x in selected)
                for k in ("mesh_ns","submit_ns","completion_ns"):
                    summary[str(variant)]["first_"+k]=median(x["passes"][0][k] for x in selected)
            output[name][str(batched)][str(compare)]={"median_pair_speedup":median(pairs),"pairs":pairs,"first_pairs":paired(first),"load_combined_pairs":paired(lambda x:load(x)+total(x)),"summary":summary,"rows":rows}
print(json.dumps({"cases":output,"timing_contract":"combined_ms includes CPU region mesh aggregation + CPU submit wall + post-submit completion wait wall; not raw GPU timestamps. CPU alloc/peak and prefix-at-risk are logical allocation requests/envelope, not physical allocator copies; GPU peak logical API envelope, not physical VRAM"},indent=2))
