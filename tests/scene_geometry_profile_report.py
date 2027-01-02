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
        "content_id_runs","content_singleton_runs","content_distinct_equal_adjacent","content_compare_calls","content_compare_requested_bytes","content_homogeneous_draws","content_homogeneous_objects","content_duplicate_vertices","content_duplicate_indices","content_eligible_draws","content_eligible_objects","content_eligible_duplicate_vertices","content_eligible_duplicate_indices","content_eligible_created","content_probe_ns")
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
        if not values["unmatched_merged"]:
            for prefix,total in (("class_","merged_indices"),("class_rejected_","rejected_indices")):
                counts=[values[prefix+k+"_indices"] for k in ("rigid","wind","bend","unknown")]
                assert sum(counts)>=values[total] and counts[0]+max(counts[1:])<=values[total]
        assert values["merged_created"]<=values["merged_draws"]
        assert values["merged_draws"]<=values["merged_id_runs"]<=values["merged_objects"]
        assert values["merged_singleton_runs"]<=values["merged_id_runs"]
        assert values["homogeneous_eligible_draws"]<=values["homogeneous_draws"]<=values["merged_draws"]
        assert values["homogeneous_eligible_objects"]<=values["homogeneous_objects"]<=values["merged_objects"]
        assert values["homogeneous_eligible_created"]<=min(values["merged_created"],values["homogeneous_eligible_draws"])
        for kind in ("vertices","indices"):
            assert values["homogeneous_eligible_duplicate_"+kind]<=values["homogeneous_duplicate_"+kind]<=values["merged_"+kind]
        assert values["merged_draws"]<=values["content_id_runs"]<=values["merged_objects"]
        assert values["content_singleton_runs"]<=values["content_id_runs"]
        assert values["content_distinct_equal_adjacent"]<=values["merged_objects"]-values["merged_draws"]
        assert values["content_eligible_draws"]<=values["content_homogeneous_draws"]<=values["merged_draws"]
        assert values["content_eligible_objects"]<=values["content_homogeneous_objects"]<=values["merged_objects"]
        assert values["content_eligible_created"]<=min(values["merged_created"],values["content_eligible_draws"])
        for kind in ("vertices","indices"):
            assert values["content_eligible_duplicate_"+kind]<=values["content_duplicate_"+kind]<=values["merged_"+kind]
            assert values["homogeneous_eligible_duplicate_"+kind]<=values["content_eligible_duplicate_"+kind]
        ledger[key]=values

all_samples=[sample for case in source["cases"] for sample in case["samples"]]
assert [case["name"] for case in source["cases"]]==["sparse512","mixed128"]
assert len(all_samples)==40 and [s["serial"] for s in all_samples]==list(range(1,41))
assert set(headers)==set(range(1,41))
expected={(s["serial"],stage) for s in all_samples if s["phase"]=="B" for stage in STAGES}
assert set(ledger)==expected
layouts=set()
for s in all_samples:
    diag,v,i,b=headers[s["serial"]]
    assert diag==(s["phase"]=="B")
    if diag:
        assert v>0 and i==4 and b>0
        layouts.add((v,i,b))
    else:assert v==i==b==0
assert len(layouts)==1
vsize,isize,bsize=next(iter(layouts))
bw=source["hardware"]["memory_copy"]["payload_bytes_per_second"]
assert bw>0
results=[]
positive={"merged":False,"instanced":False,"bend_stream":False,"active_bend":False,"wave_on":False,"wave_off":False,"active_wind_on":False}
wind_off=[]
for case in source["cases"]:
    assert case["source_exact"] and case["project_state_exact"]
    assert case["near"]+case["far"]==case["objects"] and case["point_lights"]==4
    if case["name"]=="mixed128":
        assert case["checkerboard_isolated_blocks"]==2048 and case["checkerboard_copies"]==2
        assert case["shared_scenery_resource"] and 0<case["native_bend_marker"]<45 and len(case["checkerboard_sha256"])==64
        assert all(case["wind_changed"].values()) and len(case["wind_changed"])==2 and len(case["leaf_source_sha256"])==64
    samples=case["samples"]
    for renderer in ("standard","realistic"):
        for frame,wind_mode in ((0,"on"),(10,"on"))+(((10,"off"),) if case["name"]=="mixed128" else ()):
            group=[s for s in samples if s["renderer"]==renderer and s["frame"]==frame and s["wind_mode"]==wind_mode]
            assert len(group)==4 and [s["phase"] for s in group]==["A","B","B","A"]
            assert len({s["png_sha256"] for s in group})==1
            entry={"case":case["name"],"renderer":renderer,"frame":frame,"wind_mode":wind_mode}
            entry["timing_only_A_ms"]={name:statistics.median(s["timing_ms"][name] for s in group if s["phase"]=="A")
                                       for name in ("render","total")}
            entry["diagnostic_B_ms"]={name:statistics.median(s["timing_ms"][name] for s in group if s["phase"]=="B")
                                        for name in ("render","total")}
            entry["diagnostic_overhead_ratio_render"]=entry["diagnostic_B_ms"]["render"]/entry["timing_only_A_ms"]["render"]
            stages={}
            for stage in STAGES:
                measured=[ledger[s["serial"],stage] for s in group if s["phase"]=="B"]
                stats={field:statistics.median(m[field] for m in measured) for field in FIELDS}
                counts={field:[min(m[field] for m in measured),max(m[field] for m in measured)] for field in FIELDS}
                vertices=sum(stats[k+"_vertices"] for k in ("direct","instanced","merged"))
                indices=sum(stats[k+"_indices"] for k in ("direct","instanced","merged"))
                bend=sum(stats[k+"_bend_vertices"] for k in ("direct","instanced","merged"))
                logical=vertices*vsize+indices*isize+bend*bsize
                rejected=stats["rejected_vertices"]*vsize+stats["rejected_indices"]*isize+stats["rejected_bend_vertices"]*bsize
                valid=all(m["unmatched_merged"]==0 for m in measured)
                value={"counts_median":stats,"counts_min_max":counts,"probe_frustum_shader_mode_consistent":valid,
                       "rejected_deformation_flagged_indices":stats["rejected_deformed_indices"],
                       "rejected_unflagged_indices_if_probe_valid":stats["rejected_indices"]-stats["rejected_deformed_indices"] if valid else None,
                       "logical_index_bytes":indices*isize,"logical_vertex_bytes":vertices*vsize,"logical_bend_stream_bytes":bend*bsize,
                       "logical_geometry_bytes":logical,
                       "homogeneous_duplicate_geometry_bytes":stats["homogeneous_duplicate_vertices"]*vsize+stats["homogeneous_duplicate_indices"]*isize,
                       "homogeneous_eligible_duplicate_geometry_bytes":stats["homogeneous_eligible_duplicate_vertices"]*vsize+stats["homogeneous_eligible_duplicate_indices"]*isize,
                       "content_duplicate_geometry_bytes":stats["content_duplicate_vertices"]*vsize+stats["content_duplicate_indices"]*isize,
                       "content_eligible_duplicate_geometry_bytes":stats["content_eligible_duplicate_vertices"]*vsize+stats["content_eligible_duplicate_indices"]*isize,"logical_rejected_bytes_if_probe_valid":rejected if valid else None,
                       "rejected_index_fraction_if_probe_valid":stats["rejected_indices"]/indices if valid and indices else None,
                       "required_logical_payload_gb_per_s_at_60_frames":logical*60/1e9,
                       "conditional_cpu_copy_equivalent_ms":logical/bw*1000}
                if stage!="outside_render_high":
                    value["timing_only_A_stage_ms"]=statistics.median(s["render_pass_ms"][stage] for s in group if s["phase"]=="A")
                    value["diagnostic_B_stage_ms"]=statistics.median(s["render_pass_ms"][stage] for s in group if s["phase"]=="B")
                stages[stage]=value
                if case["name"]=="mixed128":
                    positive["instanced"]|=stats["instanced_draws"]>0
                    positive["bend_stream"]|=bend>0
                    positive["active_bend"]|=stats["class_bend_indices"]>0
                    positive["wave_"+wind_mode]|=stats["class_wave_indices"]>0
                    if wind_mode=="on":positive["active_wind_on"]|=stats["class_wind_indices"]>0
                    else:wind_off.append(stats["class_wind_indices"])
                if case["name"]=="sparse512":positive["merged"]|=stats["merged_draws"]>0
            entry["stages"]=stages
            results.append(entry)
report={"revision":source["revision"],"graphics":source["graphics"],"hardware":source["hardware"],
        "layout_bytes":{"vertex":vsize,"index":isize,"bend":bsize},"positive_paths":positive,
        "method":"A/B/B/A same optimized binary; A existing render profile plus inactive scene counters; B adds exact frustum comparisons and counters, no new culling. B timings overhead only, not candidate gains.",
        "byte_model":"Logical vertex/index equivalents incl instances and allocated bend stream, not actual unique shaders, resident reads, physical DRAM/VRAM traffic or upload. Conditional copy equivalent uses measured single-process CPU payload rate, not GPU bandwidth or a universal lower bound. Only a planning bound if every logical byte streams once at that rate.",
        "correctness":"Exact PNG bytes repeated in each native frame plus changed animation positive, unchanged live state and source, full parsed project equality; bounds rejection counts diagnostic only; rigid means no detected wind branch and no renderer active bend for the actual per-object uniform/mesh state, not proof of all-shader spatial culling safety. Wind/bend/unknown classes may overlap.",
        "results":results}
opts.output.write_text(json.dumps(report,indent=2),encoding="utf-8")
for row in results:
    for stage in ("gbuffers","shadows"):
        s=row["stages"][stage]
        print(row["case"],row["renderer"],row["frame"],row["wind_mode"],stage,
              f"A={s['timing_only_A_stage_ms']:.3f}ms",f"B={s['diagnostic_B_stage_ms']:.3f}ms",
              "logical_indices",s["counts_median"]["direct_indices"]+s["counts_median"]["instanced_indices"]+s["counts_median"]["merged_indices"],
              "rejected_indices",s["counts_median"]["rejected_indices"],
              "valid",s["probe_frustum_shader_mode_consistent"],"conditional_bytes",s["logical_geometry_bytes"],
              "rigid_rejected",s["counts_median"]["class_rejected_rigid_indices"],"wind_rejected",s["counts_median"]["class_rejected_wind_indices"],
              "bend_rejected",s["counts_median"]["class_rejected_bend_indices"],"unknown_rejected",s["counts_median"]["class_rejected_unknown_indices"],
              "same_id_batches",s["counts_median"]["homogeneous_draws"],"eligible",s["counts_median"]["homogeneous_eligible_draws"],
              "id_runs",s["counts_median"]["merged_id_runs"],"singleton_runs",s["counts_median"]["merged_singleton_runs"],
              "eligible_duplicate_bytes",s["homogeneous_eligible_duplicate_geometry_bytes"],"created",s["counts_median"]["merged_created"],
              "create_ns",s["counts_median"]["merged_create_ns"],"probe_ns",s["counts_median"]["homogeneous_probe_ns"],
              "content_runs",s["counts_median"]["content_id_runs"],"content_distinct_equal_adjacent",s["counts_median"]["content_distinct_equal_adjacent"],
              "content_homogeneous",s["counts_median"]["content_homogeneous_draws"],"content_eligible",s["counts_median"]["content_eligible_draws"],
              "content_eligible_duplicate_bytes",s["content_eligible_duplicate_geometry_bytes"],"content_probe_ns",s["counts_median"]["content_probe_ns"],
              flush=True)
assert all(positive.values()) and wind_off and max(wind_off)==0,("missing actual renderer path",positive,wind_off)
print("native geometry profile verified paired exact images, all positive submission paths and diagnostic work ledgers")
