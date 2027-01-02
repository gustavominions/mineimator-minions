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
FIELDS=["reset_calls","reset_evicted_batches","reset_evicted_bytes","reset_ns","reset_bad","reset_deferred_deleted","scratch_released","direct_draws","direct_indices","instanced_draws","instanced_indices","merged_draws","original_merged_indices","actual_merged_indices","merged_objects","bend_merged_draws","cache_created","cache_reused","proof_attempts","proof_indices","prep_ns","proof_ns","strict_indices","omit_matched_indices","state_rejected_indices","compact_draws","compact_indices","compact_removed","all_omitted_fallback","invalid_source_fallback","scratch_created","scratch_alloc_ns","map_ns","pack_ns","unmap_ns","bind_verify_ns","restore_ns","scratch_failures","binding_restores","opaque_compact","alpha_compact","state_verify_ns","plan_ns"]
STAGES=("setup","jitter","prepasses","gbuffers","shadows","indirect_ssao","lighting","atmosphere","effects",
        "sample_output","resolve_post","outside_render_high")
headers={}
ledger={}
raw=opts.editor_log.read_bytes()
for line in raw.decode("utf-16" if raw.startswith((b"\xff\xfe",b"\xfe\xff")) else "utf-8-sig",errors="replace").splitlines():
    line=line.strip()
    m=re.fullmatch(r"SCENE_COMPACT serial=(\d+) candidate=([01]) cold=([01]) warmup=([01])",line)
    if m:
        serial,candidate,cold,warmup=map(int,m.groups())
        assert serial not in headers
        headers[serial]=(bool(candidate),bool(cold),bool(warmup))
        continue
    m=re.fullmatch(r"SCENE_COMPACT_STAGE serial=(\d+) stage=(\w+) (.+)",line)
    if m:
        serial,stage,tail=m.groups()
        key=int(serial),stage
        assert key not in ledger and stage in STAGES
        pairs=tail.split()
        assert len(pairs)==len(FIELDS)
        values={}
        for pair,field in zip(pairs,FIELDS):
            name,x=pair.split("=")
            assert name==field and x.isdecimal(),(name,field,x)
            values[field]=int(x)
        assert values["original_merged_indices"]-values["actual_merged_indices"]==values["compact_removed"]
        assert values["compact_draws"]<=values["merged_draws"]
        assert values["compact_removed"]<=values["omit_matched_indices"]
        assert values["binding_restores"]==values["compact_draws"]
        assert values["opaque_compact"]+values["alpha_compact"]==values["compact_draws"]
        if stage!="shadows":assert values["compact_removed"]==0
        ledger[key]=values

assert [c["name"] for c in source["cases"]]==["sparse512","mixed128"]
samples=[s for case in source["cases"] for s in case["samples"]]
cleanup=source["cases"][-1]["cleanup"]
assert len(samples)==90 and [s["serial"] for s in samples]==list(range(1,91)) and cleanup["serial"]==91
assert set(headers)==set(range(1,92))
assert set(ledger)=={(serial,stage) for serial in headers for stage in STAGES}
byserial={s["serial"]:s for s in samples}
byserial[91]={"phase":"A","cold":True,"warmup":False,**cleanup}
totals={}
scratch_live=False
release_count=0
for serial in range(1,92):
    sample=byserial[serial]
    candidate,cold,warmup=headers[serial]
    assert (candidate,cold,warmup)==(sample["phase"]=="B",sample["cold"],sample["warmup"])
    counts={field:sum(ledger[serial,stage][field] for stage in STAGES) for field in FIELDS}
    totals[serial]=counts
    assert counts["reset_bad"]==counts["scratch_failures"]==counts["invalid_source_fallback"]==0,(serial,counts)
    assert counts["reset_calls"]==int(cold)
    assert counts["binding_restores"]==counts["compact_draws"]
    assert counts["compact_removed"]<=counts["omit_matched_indices"]<=counts["strict_indices"]
    if cold:
        assert counts["scratch_released"]==int(scratch_live),(serial,counts)
        release_count+=counts["scratch_released"]
        scratch_live=False
        assert counts["cache_created"]>0,("cold cache actually rebuilt",serial)
    else:
        assert counts["scratch_released"]==0 and counts["reset_evicted_batches"]==0
        assert counts["cache_reused"]>0,("warm cache actually reused",serial)
    if counts["scratch_created"]:
        assert candidate and counts["scratch_created"]==1 and not scratch_live,(serial,counts)
        scratch_live=True
    if counts["compact_draws"]:
        assert candidate and scratch_live and counts["compact_removed"]>0 and counts["compact_indices"]>0
    if not candidate:
        for k in ("proof_attempts","strict_indices","compact_draws","compact_removed","scratch_created","map_ns","pack_ns","unmap_ns"):
            assert counts[k]==0,(serial,k,counts[k])
assert not scratch_live and release_count>0 and totals[91]["reset_calls"]==1 and totals[91]["compact_draws"]==0

for case in source["cases"]:
    assert case["source_exact"] and case["project_state_exact"]
    assert case["near"]+case["far"]==case["objects"] and case["point_lights"]==4
    if case["name"]=="mixed128":
        assert all(case["wind_changed"].values()) and len(case["wind_changed"])==2
        assert all(case["alpha_changed"].values()) and len(case["alpha_changed"])==2
        assert case["alpha_marker"]==.5 and 0<case["cross_marker"]<10000
        assert case["shared_scenery_resource"] and 0<case["native_bend_marker"]<45
        assert len(case["checkerboard_sha256"])==64 and len(case["leaf_source_sha256"])==64
        assert any(totals[s["serial"]]["instanced_draws"]>0 for s in case["samples"])
        assert any(totals[s["serial"]]["bend_merged_draws"]>0 for s in case["samples"])

same_fields=("direct_draws","direct_indices","instanced_draws","instanced_indices","merged_draws","original_merged_indices","merged_objects","bend_merged_draws")
clock_fields=("prep_ns","proof_ns","plan_ns","scratch_alloc_ns","map_ns","pack_ns","unmap_ns","bind_verify_ns","restore_ns","state_verify_ns","reset_ns")
results=[]
bw=source["hardware"]["memory_copy"]["payload_bytes_per_second"]
assert bw>0
for case in source["cases"]:
    for renderer in ("standard","realistic"):
        for frame,wind_mode in ((0,"on"),(10,"on"))+(((10,"off"),) if case["name"]=="mixed128" else ()):
            config=[s for s in case["samples"] if s["renderer"]==renderer and s["frame"]==frame and s["wind_mode"]==wind_mode]
            assert len(config)==9 and len({s["png_sha256"] for s in config})==1
            warmup=[s for s in config if s["warmup"]]
            assert len(warmup)==1 and warmup[0]["phase"]=="B"
            for cold in (True,False):
                group=[s for s in config if s["cold"]==cold and not s["warmup"]]
                assert len(group)==4 and [s["phase"] for s in group]==["A","B","B","A"]
                a=[s for s in group if s["phase"]=="A"];b=[s for s in group if s["phase"]=="B"]
                for field in same_fields:
                    assert len({totals[s["serial"]][field] for s in group})==1,("original batch work changed",case["name"],renderer,frame,cold,field)
                    assert len({ledger[s["serial"],"shadows"][field] for s in group})==1,("original shadow batch work changed",case["name"],renderer,frame,cold,field)
                if cold:
                    for field in ("cache_created","cache_reused"):
                        assert len({totals[s["serial"]][field] for s in group})==1,("controlled cold original cache work differed",case["name"],renderer,frame,field)
                if case["name"]=="sparse512":
                    assert all(totals[s["serial"]]["compact_draws"]>0 for s in b),("no actual compact positive",renderer,frame,cold)
                if any(totals[s["serial"]]["compact_draws"] for s in b):
                    if cold:assert all(totals[s["serial"]]["scratch_created"]==1 for s in b)
                    else:
                        assert totals[warmup[0]["serial"]]["scratch_created"]==1
                        assert all(totals[s["serial"]]["scratch_created"]==0 for s in b)
                entry={"case":case["name"],"renderer":renderer,"frame":frame,"wind_mode":wind_mode,"cold":cold}
                med=lambda rows,fn:statistics.median(fn(s) for s in rows)
                metrics={"render":lambda s:s["timing_ms"]["render"],"total":lambda s:s["timing_ms"]["total"],
                         "wall":lambda s:s["wall_ms"],"shadows":lambda s:s["render_pass_ms"]["shadows"]}
                entry["a_ms"]={k:med(a,fn) for k,fn in metrics.items()}
                entry["b_ms"]={k:med(b,fn) for k,fn in metrics.items()}
                entry["paired_delta_ms"]={k:[fn(group[1])-fn(group[0]),fn(group[2])-fn(group[3])] for k,fn in metrics.items()}
                entry["a_counts"]={f:med(a,lambda s:totals[s["serial"]][f]) for f in FIELDS}
                entry["b_counts"]={f:med(b,lambda s:totals[s["serial"]][f]) for f in FIELDS}
                entry["a_shadow_counts"]={f:med(a,lambda s:ledger[s["serial"],"shadows"][f]) for f in FIELDS}
                entry["b_shadow_counts"]={f:med(b,lambda s:ledger[s["serial"],"shadows"][f]) for f in FIELDS}
                entry["b_cost_ms"]={f:entry["b_counts"][f]/1e6 for f in clock_fields}
                entry["a_reset_ms"]=entry["a_counts"]["reset_ns"]/1e6
                entry["conditional_mapped_index_payload_copy_ms"]=entry["b_counts"]["compact_indices"]*4/bw*1000
                entry["mapped_index_payload_bytes"]=entry["b_counts"]["compact_indices"]*4
                results.append(entry)
report={"revision":source["revision"],"graphics":source["graphics"],"hardware":source["hardware"],"results":results,
        "correctness":"all 90 native profiles and final cleanup exact baseline PNG/source/state; original full batch order/count/index and direct/instanced draw work identical. Controlled empty original batch cache before each cold run; warm ABBA preceded by explicitly excluded candidate scratch warmup; final owned scratch released and cache reset verified. Not full process startup or source mesh metadata build timing.",
        "measurement":"same optimized binary, A original full index draw, B compact point-depth index stream only, no cache key or vertex/slot change. B proof, plan, scratch alloc, map, pack, unmap, bind/restore and AA state query measured; raw native render/shadow/wall timings and cold reset cost separate. Copy-equivalent is same-run CPU bytearray payload throughput, not GPU transfer or hardware FPS."}
opts.output.write_text(json.dumps(report,indent=2),encoding="utf-8")
for r in results:
    s=r["b_shadow_counts"];a=r["a_shadow_counts"]
    print(r["case"],r["renderer"],r["frame"],r["wind_mode"],"cold" if r["cold"] else "warm",
          "render",round(r["a_ms"]["render"],3),"->",round(r["b_ms"]["render"],3),
          "shadows",round(r["a_ms"]["shadows"],3),"->",round(r["b_ms"]["shadows"],3),
          "indices",a["actual_merged_indices"],"->",s["actual_merged_indices"],"removed",s["compact_removed"],
          "proof/plan/map/pack/unmap",*[round(r["b_cost_ms"][k],3) for k in ("proof_ns","plan_ns","map_ns","pack_ns","unmap_ns")],flush=True)
print("native shadow compact verified exact paired renders, cold/warm batch ledger and binding ownership",flush=True)
