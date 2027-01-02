import argparse
import json
import re
import statistics
from pathlib import Path

parser=argparse.ArgumentParser()
parser.add_argument("--editor-log",required=True,type=Path)
parser.add_argument("--fixture",required=True,type=Path)
parser.add_argument("--output",required=True,type=Path)
opts=parser.parse_args()
source=json.loads(opts.fixture.read_text(encoding="utf-8"))
FIELDS=("direct_draws","direct_objects","direct_vertices","direct_indices","direct_bend_vertices",
        "instanced_draws","instanced_objects","instanced_vertices","instanced_indices","instanced_bend_vertices",
        "merged_draws","merged_objects","merged_vertices","merged_indices","merged_bend_vertices",
        "rejected_objects","rejected_vertices","rejected_indices","rejected_bend_vertices","rejected_deformed_objects","rejected_deformed_indices",
        "unmatched_merged","union_culled_objects","union_culled_vertices","union_culled_indices",
        "instance_culled_objects","instance_culled_vertices","instance_culled_indices","direct_not_submitted",
        "list_calls","list_rows","list_visible","transparent_rows",
        "class_rigid_indices","class_wind_indices","class_bend_indices","class_unknown_indices","class_wave_indices",
        "class_rejected_rigid_indices","class_rejected_wind_indices","class_rejected_bend_indices","class_rejected_unknown_indices","class_rejected_wave_indices",
        "merged_created","merged_create_ns","merged_id_runs","merged_singleton_runs","homogeneous_draws","homogeneous_objects","homogeneous_duplicate_vertices","homogeneous_duplicate_indices","homogeneous_eligible_draws","homogeneous_eligible_objects","homogeneous_eligible_duplicate_vertices","homogeneous_eligible_duplicate_indices","homogeneous_eligible_created","homogeneous_probe_ns",
        "content_id_runs","content_singleton_runs","content_distinct_equal_adjacent","content_compare_calls","content_compare_requested_bytes","content_homogeneous_draws","content_homogeneous_objects","content_duplicate_vertices","content_duplicate_indices","content_eligible_draws","content_eligible_objects","content_eligible_duplicate_vertices","content_eligible_duplicate_indices","content_eligible_created","content_probe_ns","cold_reset_calls","cold_reset_bad","cold_reset_bytes","cold_reset_ns","native_content_draws","native_content_objects","native_content_vertices","native_content_indices")
STAGES=("setup","jitter","prepasses","gbuffers","shadows","indirect_ssao","lighting","atmosphere","effects",
        "sample_output","resolve_post","outside_render_high")
headers={}
ledger={}
raw=opts.editor_log.read_bytes()
for line in raw.decode("utf-16" if raw.startswith((b"\xff\xfe",b"\xfe\xff")) else "utf-8-sig",errors="replace").splitlines():
    line=line.strip()
    m=re.fullmatch(r"SCENE_GEOMETRY_PROFILE serial=(\d+) diagnostic=([01]) vertex_size=(\d+) index_size=(\d+) bend_size=(\d+)",line)
    if m:
        serial,diag,v,i,b=map(int,m.groups())
        assert serial not in headers
        headers[serial]=(diag,v,i,b)
        continue
    m=re.fullmatch(r"SCENE_GEOMETRY_STAGE serial=(\d+) stage=(\w+) (.+)",line)
    if m:
        serial,stage,tail=m.groups()
        key=int(serial),stage
        assert key not in ledger and stage in STAGES
        pairs=tail.split()
        assert len(pairs)==len(FIELDS)
        values={}
        for pair,field in zip(pairs,FIELDS):
            name,x=pair.split("=")
            assert name==field and x.isdecimal()
            values[field]=int(x)
        assert values["list_visible"]<=values["list_rows"]
        for plural in ("objects","vertices","indices","bend_vertices"):
            assert values["rejected_"+plural]<=values["merged_"+plural]
        assert values["rejected_deformed_objects"]<=values["rejected_objects"]
        assert values["rejected_deformed_indices"]<=values["rejected_indices"]
        for kind in ("rigid","wind","bend","unknown","wave"):
            assert values[f"class_rejected_{kind}_indices"]<=values["rejected_indices"]
            assert values[f"class_rejected_{kind}_indices"]<=values[f"class_{kind}_indices"]<=values["merged_indices"]
        if headers[key[0]][0] and not values["unmatched_merged"]:
            for prefix,total in (("class_","merged_indices"),("class_rejected_","rejected_indices")):
                counts=[values[prefix+k+"_indices"] for k in ("rigid","wind","bend","unknown")]
                assert sum(counts)>=values[total] and counts[0]+max(counts[1:])<=values[total]
        assert values["merged_created"]<=values["merged_draws"]
        assert values["native_content_draws"]<=values["merged_draws"]
        assert values["native_content_objects"]<=values["merged_objects"]
        assert values["native_content_vertices"]+values["content_eligible_duplicate_vertices"]<=values["merged_vertices"]
        assert values["native_content_indices"]+values["content_eligible_duplicate_indices"]<=values["merged_indices"]
        assert not values["cold_reset_bad"]
        ledger[key]=values

all_samples=[s for case in source["cases"] for s in case["samples"]]
assert len(all_samples)==90 and [s["serial"] for s in all_samples]==list(range(1,91))
assert set(headers)==set(range(1,91))
assert set(ledger)=={(s["serial"],stage) for s in all_samples for stage in STAGES}
layouts=set()
for s in all_samples:
    diag,v,i,b=headers[s["serial"]]
    assert diag==(s["phase"]=="B") and v>0 and i==4 and b>0
    layouts.add((v,i,b))
    rows=[ledger[s["serial"],stage] for stage in STAGES]
    assert sum(x["cold_reset_calls"] for x in rows)==int(s["cold"])
    assert sum(x["native_content_draws"] for x in rows)==0 if s["phase"]=="A" else True
assert len(layouts)==1
vsize,isize,bsize=next(iter(layouts))
results=[]
positive={"candidate":False,"cold":False,"fallback":False,"instanced":False,"active_bend":False,"wave_on":False,"wave_off":False,"active_wind_on":False,"transparent":False}
for case in source["cases"]:
    assert case["source_exact"] and case["project_state_exact"]
    assert case["near"]+case["far"]==case["objects"] and case["point_lights"]==4
    if case["name"]=="mixed128":assert all(case["wind_changed"].values()) and 0<case["native_bend_marker"]<45
    samples=case["samples"]
    for renderer in ("standard","realistic"):
        for frame,wind_mode in ((0,"on"),(10,"on"))+(((10,"off"),) if case["name"]=="mixed128" else ()):
            group=[s for s in samples if s["renderer"]==renderer and s["frame"]==frame and s["wind_mode"]==wind_mode]
            assert len(group)==9 and [s["phase"] for s in group]==["A","B","B","A","B","A","B","B","A"]
            assert len({s["png_sha256"] for s in group})==1
            for cold in (True,False):
                a=[s for s in group if s["cold"]==cold and not s["warmup"] and s["phase"]=="A"]
                b=[s for s in group if s["cold"]==cold and not s["warmup"] and s["phase"]=="B"]
                assert len(a)==len(b)==2
                row={"case":case["name"],"renderer":renderer,"frame":frame,"wind_mode":wind_mode,"cold":cold,"stages":{}}
                for label,ss in (("A",a),("B",b)):
                    row[label+"_render_ms"]=statistics.mean(s["timing_ms"]["render"] for s in ss)
                    row[label+"_total_ms"]=statistics.mean(s["timing_ms"]["total"] for s in ss)
                for stage in STAGES:
                    ar=[ledger[s["serial"],stage] for s in a];br=[ledger[s["serial"],stage] for s in b]
                    av={k:statistics.mean(x[k] for x in ar) for k in FIELDS};bv={k:statistics.mean(x[k] for x in br) for k in FIELDS}
                    for k in ("direct_draws","direct_vertices","direct_indices","instanced_draws","instanced_vertices","instanced_indices","merged_draws","merged_objects","merged_vertices","merged_indices"):
                        assert av[k]==bv[k],(case["name"],renderer,frame,wind_mode,cold,stage,k,av[k],bv[k])
                    st={"A_counts":av,"B_counts":bv,"candidate_duplicate_bytes":bv["content_eligible_duplicate_vertices"]*vsize+bv["content_eligible_duplicate_indices"]*isize}
                    if stage!="outside_render_high":
                        st["A_ms"]=statistics.mean(s["render_pass_ms"][stage] for s in a)
                        st["B_ms"]=statistics.mean(s["render_pass_ms"][stage] for s in b)
                    row["stages"][stage]=st
                    positive["candidate"]|=bv["native_content_draws"]>0
                    positive["cold"]|=cold and av["merged_created"]>bv["merged_created"]
                    if case["name"]=="mixed128":
                        positive["fallback"]|=bv["merged_draws"]>bv["native_content_draws"]
                        positive["instanced"]|=bv["instanced_draws"]>0
                        positive["active_bend"]|=bv["class_bend_indices"]>0
                        positive["wave_"+wind_mode]|=bv["class_wave_indices"]>0
                        positive["active_wind_on"]|=wind_mode=="on" and bv["class_wind_indices"]>0
                        positive["transparent"]|=bv["transparent_rows"]>0
                results.append(row)
                print(case["name"],renderer,frame,wind_mode,"cold" if cold else "warm",row["A_render_ms"],"->",row["B_render_ms"],"shadow",row["stages"]["shadows"]["A_ms"],"->",row["stages"]["shadows"]["B_ms"],"candidate shadow",row["stages"]["shadows"]["B_counts"]["native_content_draws"],flush=True)
opts.output.write_text(json.dumps({"revision":source["revision"],"hardware":source["hardware"],"positive":positive,"results":results},indent=2),encoding="utf-8")
assert all(positive.values()),positive
print("native geometry profile verified paired exact images, all positive submission paths and diagnostic work ledgers")
