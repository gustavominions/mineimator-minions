import argparse
import json
import re
import statistics
import math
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
        "clip_attempt_objects","clip_attempt_indices","clip_attempt_ns","clip_matched_indices","clip_strict_indices","clip_state_unknown_indices","clip_verify_ns",
        "fast_prep_ns","fast_attempt_ns","fast_attempt_indices","fast_strict_indices","fast_overlap_indices","fast_only_indices","slow_only_indices",
        "slow_class_ns","fast_class_ns","metadata_mismatch")
STAGES=("setup","jitter","prepasses","gbuffers","shadows","indirect_ssao","lighting","atmosphere","effects",
        "sample_output","resolve_post","outside_render_high")
headers={}
ledger={}
clip_samples=[]
raw=opts.editor_log.read_bytes()
for line in raw.decode("utf-16" if raw.startswith((b"\xff\xfe",b"\xfe\xff")) else "utf-8-sig",errors="replace").splitlines():
    line=line.strip()
    if line.startswith("SCENE_CLIP_SAMPLE "):
        row=dict(x.split("=",1) for x in line.split()[1:])
        for key in ("serial","d3d","raw_valid","same_model","finite","local_exact","corners_finite","indices","model_offset","object_slot","object_size"):
            row[key]=int(row[key])
        for key,n in (("point",12),("model",16),("host",16),("bounds",6),("old_far",6),("fast_far",6)):
            row[key]=[float(x) for x in row[key].split(",")]
            assert len(row[key])==n
        for key in ("slow_mask","fast_mask","corner_mask"):
            row[key]=[int(x) for x in row[key].split(",")]
            assert len(row[key])==6 and all(0<=x<=63 for x in row[key])
        clip_samples.append(row)
        continue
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
        assert values['clip_strict_indices']+values['clip_state_unknown_indices']<=values['clip_matched_indices']<=values['class_rejected_rigid_indices']
        assert values['clip_matched_indices']<=values['clip_attempt_indices']
        assert values['fast_attempt_indices']==values['clip_attempt_indices']
        assert values['fast_strict_indices']==values['fast_overlap_indices']+values['fast_only_indices']
        assert values['clip_strict_indices']==values['fast_overlap_indices']+values['slow_only_indices']
        assert values['fast_strict_indices']<=values['clip_matched_indices']
        assert values['metadata_mismatch']==0
        ledger[key]=values

all_samples=[sample for case in source["cases"] for sample in case["samples"]]
assert [case["name"] for case in source["cases"]]==["sparse512","mixed128"]
assert len(all_samples)==40 and [s["serial"] for s in all_samples]==list(range(1,41))
sample_by_serial={s['serial']:(case['name'],s) for case in source['cases'] for s in case['samples']}
for row in clip_samples:
    assert row['serial'] in sample_by_serial and sample_by_serial[row['serial']][1]['phase']=='B'
    row['case']=sample_by_serial[row['serial']][0]
    row['renderer']=sample_by_serial[row['serial']][1]['renderer']
    assert sum(s['serial']==row['serial'] for s in clip_samples)<=8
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
positive={"merged":False,"instanced":False,"bend_stream":False,"active_bend":False,"wave_on":False,"wave_off":False,"active_wind_on":False,"strict_shadow_sparse":False,"fast_shadow_sparse":False}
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
                       "logical_geometry_bytes":logical,"logical_rejected_bytes_if_probe_valid":rejected if valid else None,
                       "rejected_index_fraction_if_probe_valid":stats["rejected_indices"]/indices if valid and indices else None,
                       "required_logical_payload_gb_per_s_at_60_frames":logical*60/1e9,
                       "conditional_cpu_copy_equivalent_ms":logical/bw*1000,
                       "strict_clip_rejected_index_fraction":stats["clip_strict_indices"]/indices if valid and indices else None,
                       "strict_clip_proof_cpu_ms":stats["clip_attempt_ns"]/1e6,
                       "strict_clip_state_verify_ms":stats["clip_verify_ns"]/1e6,
                       "conditional_compact_index_copy_ms":(indices-stats["clip_strict_indices"])*isize/bw*1000 if valid else None,
                       "fast_clip_rejected_index_fraction":stats["fast_strict_indices"]/indices if valid and indices else None,
                       "fast_clip_prep_ms":stats["fast_prep_ns"]/1e6,
                       "fast_clip_proof_cpu_ms":stats["fast_attempt_ns"]/1e6,
                       "old_scan_class_cost_ms":stats["slow_class_ns"]/1e6,
                       "fast_layout_class_cost_ms":stats["fast_class_ns"]/1e6,
                       "conditional_fast_compact_index_copy_ms":(indices-stats["fast_strict_indices"])*isize/bw*1000 if valid else None}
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
                if case["name"]=="sparse512":
                    positive["merged"]|=stats["merged_draws"]>0
                    if stage=="shadows":
                        positive["strict_shadow_sparse"]|=valid and stats["clip_strict_indices"]>0
                        positive["fast_shadow_sparse"]|=valid and stats["fast_strict_indices"]>0
            entry["stages"]=stages
            results.append(entry)
d3d=source['graphics'].startswith('D3D11')
dependency=[]
for row in clip_samples:
    if not (row['d3d'] and row['case']=='sparse512' and row['raw_valid'] and row['same_model'] and row['finite'] and row['local_exact'] and row['corners_finite'] and row['model']==row['host']):continue
    if not all(math.isfinite(x) for key in ('point','model','host','bounds','old_far','fast_far') for x in row[key]):continue
    if not all(row['fast_mask']) or not all(row['corner_mask']) or ledger[row['serial'],'shadows']['fast_only_indices']<=0:continue
    for face in range(6):
        if row['slow_mask'][face]==0 and row['fast_mask'][face]&16 and row['corner_mask'][face]&16 and row['old_far'][face]<=0<row['fast_far'][face]:
            dependency.append({'serial':row['serial'],'renderer':row['renderer'],'face':face,'old_independent_far_margin':row['old_far'][face],'fast_signed_far_margin':row['fast_far'][face]})
            break
report={"revision":source["revision"],"graphics":source["graphics"],"hardware":source["hardware"],
        "layout_bytes":{"vertex":vsize,"index":isize,"bend":bsize},"positive_paths":positive,
        "method":"A/B/B/A same optimized binary; A existing render profile plus inactive scene counters; B adds exact frustum comparisons and counters, strict interval and fast support proof (separate costs), actual metadata cross-check, and GL AA state verification. No new culling. B timings overhead only, not candidate gains.",
        "byte_model":"Logical vertex/index equivalents incl instances and allocated bend stream, not actual unique shaders, resident reads, physical DRAM/VRAM traffic or upload. Conditional copy equivalent uses measured single-process CPU payload rate, not GPU bandwidth or a universal lower bound. Only a planning bound if every logical byte streams once at that rate.",
        "correctness":"Exact PNG bytes repeated in each native frame plus changed animation positive, unchanged live state and source, full parsed project equality; bounds rejection counts diagnostic only; rigid means no detected wind branch and no renderer active bend for the actual per-object uniform/mesh state, not proof of all-shader spatial culling safety. Wind/bend/unknown classes may overlap. Strict clip subset is source-backed finite Float32 interval proof for point depth shader only, GL single-view XY or six-face explicit geometry shader inequalities; no changes to actual indices. Proof attempt CPU cost includes attempts in union-culled batches; GL AA verification cost separate. Fast support prep and proof separately counted, old scan/class timing includes class ledger updates, fast layout/class does not. Metadata validated by old packed bit scan and raw bounds enclosure on considered objects. Fast and slow subsets independently proved and may differ; D3D requires actual raw native point parameters/model/local bounds and eight-corner evidence of old independent interval false negative with positive signed far margin in each renderer, not just a fast positive count. No index mutation.",
        "results":results,"actual_point_samples":clip_samples,"actual_dependency_evidence":dependency}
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
              "clip_strict",s["counts_median"]["clip_strict_indices"],"clip_cpu_ms",round(s["strict_clip_proof_cpu_ms"],3),
              "clip_verify_ms",round(s["strict_clip_state_verify_ms"],3),
              "fast_strict",s["counts_median"]["fast_strict_indices"],"fast_overlap",s["counts_median"]["fast_overlap_indices"],
              "fast_only",s["counts_median"]["fast_only_indices"],"slow_only",s["counts_median"]["slow_only_indices"],
              "fast_prep_ms",round(s["fast_clip_prep_ms"],3),"fast_cpu_ms",round(s["fast_clip_proof_cpu_ms"],3),
              "old_class_ms",round(s["old_scan_class_cost_ms"],3),"fast_class_ms",round(s["fast_layout_class_cost_ms"],3),
              flush=True)
assert all(v for k,v in positive.items() if k!="strict_shadow_sparse") and wind_off and max(wind_off)==0,("missing actual renderer path",positive,wind_off)
for renderer in ("standard","realistic"):
    relevant=[r["stages"]["shadows"] for r in results if r["case"]=="sparse512" and r["renderer"]==renderer]
    assert any(s["probe_frustum_shader_mode_consistent"] and s["counts_median"]["fast_strict_indices"]>0 for s in relevant),("fast proof missing",renderer)
    if not d3d:assert any(s["probe_frustum_shader_mode_consistent"] and s["counts_median"]["clip_strict_indices"]>0 for s in relevant),("old interval proof missing",renderer)
if d3d:
    assert {r["renderer"] for r in dependency}=={"standard","realistic"},("missing actual independent interval dependency proof",dependency)
    print("actual point-depth signed dependency verified",len(dependency),dependency[0],flush=True)
else:assert positive["strict_shadow_sparse"]
print("native geometry profile verified paired exact images, all positive submission paths and diagnostic work ledgers")
