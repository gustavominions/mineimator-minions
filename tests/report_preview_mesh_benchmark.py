from pathlib import Path
from statistics import median
import json
import hashlib
import struct
import zlib
import re
import sys

def require(ok, msg):
    if not ok:
        raise SystemExit(msg)

def canonical_nbt(raw):
    pos = 0
    def read(n):
        nonlocal pos
        require(0 <= n <= len(raw) - pos, "truncated or invalid NBT length")
        value = raw[pos:pos+n]
        pos += n
        return value
    def text():
        length = read(2)
        return length + read(struct.unpack(">H", length)[0])
    def payload(kind):
        if 1 <= kind <= 6:
            return read((1, 2, 4, 8, 4, 8)[kind-1])
        if kind == 8:
            return text()
        if kind in (7, 11, 12):
            count = read(4)
            n = struct.unpack(">i", count)[0]
            require(n >= 0, "negative NBT array length")
            return count + read(n * {7:1, 11:4, 12:8}[kind])
        if kind == 9:
            item_type = read(1)
            count = read(4)
            n = struct.unpack(">i", count)[0]
            typ = item_type[0]
            require(n >= 0 and typ <= 12 and (typ != 0 or n == 0), "invalid NBT list")
            return item_type + count + b"".join(payload(typ) for _ in range(n))
        if kind == 10:
            entries = {}
            while True:
                child = read(1)
                if child == b"\0":
                    break
                require(1 <= child[0] <= 12, "invalid NBT compound type")
                name = text()
                require(name not in entries, "duplicate NBT compound key")
                entries[name] = child + name + payload(child[0])
            return b"".join(entries[name] for name in sorted(entries)) + b"\0"
        raise SystemExit("invalid NBT payload type")
    root = read(1)
    require(root == b"\x0a", "NBT root must be compound")
    result = root + text() + payload(10)
    require(pos == len(raw), "trailing NBT bytes")
    return result

def gzip_member(data):
    decoder = zlib.decompressobj(31)
    result = decoder.decompress(data) + decoder.flush()
    require(decoder.eof and not decoder.unused_data and not decoder.unconsumed_tail, "invalid or trailing gzip data")
    return result

lines = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace").splitlines()
cases = ("dense", "terrain", "sparse", "checker", "mixed", "uniform", "uniform_materials", "buried", "dense_solid")
trials = "B"

def abba(trial, i):
    return trial if i % 4 in (1, 2) else "A"
cases_seen = {}
samples = {}
scratch = {}
fields=["quads","probes","bounds","no_section","mismatch","match","first_erase","row_erase","row_attempt","row_accept","vertex_first","vertex_reuse","vertex_conflict","vertex_grow","index_grow","vertex_risk","index_risk","sampled","merge_ns","reserve_ns","vertex_ns","index_ns","vertex_alloc_ns","index_alloc_ns","vertex_moves","index_moves","vertex_moved_used","index_moved_used","vertex_request","index_request","vertex_old_cap","index_old_cap","vertex_initial_ns","index_initial_ns"]
clock_ns=None
region_alloc={}
region_cases=("terrain","dense","checker","mixed","sparse","uniform","full_uniform","spread_checker","spread_mixed")
worker_records={}
worker_fields="slots chunks vertex_bytes index_bytes copy_ns clear_ns first_ns last_ns first_slot last_slot slot_begin slot_end".split()
aggregate_fields='inventory_ns alloc_ns alloc_calls alloc_moves moved_used requested old_capacity copy_wall_ns copy_worker_ns clear_worker_ns vertex_bytes index_bytes cleanup_ns'.split()
top = None
bw = {}
boundaries = {}
crossings = {}
world = {}
world_exports = {}
for line in lines:
    if line.startswith("PREVIEW_MESH_TRIANGLE_PROFILE "):
        m=re.fullmatch(r"PREVIEW_MESH_TRIANGLE_PROFILE (\w+) cold=(\d) sample=(\d+) variant=([AB])((?: \d+)+)",line)
        require(m is not None,"invalid triangle profile sample")
        case,cold,i,variant,counts=m.groups()
        key=case,int(cold),int(i)
        nums=[int(x) for x in counts.split()]
        require(key not in scratch and variant==abba("B",int(i)) and len(nums)==len(fields),"invalid triangle profile inventory")
        scratch[key]=(variant,dict(zip(fields,nums)))
    elif line.startswith("PREVIEW_MESH_REGION_ALLOC "):
        m=re.fullmatch(r"PREVIEW_MESH_REGION_ALLOC (\w+) sample=(\d+) variant=([AB]) load_ns=(\d+) aggregate_ns=(\d+) vertices=(\d+) indices=(\d+) source=([0-9a-f]{64}) geometry=([0-9a-f]{64})((?: \d+)+)",line)
        require(m is not None,"invalid actual region allocation record")
        name,i,variant,load,aggregate,vertices,indices,source,geometry,counts=m.groups()
        i=int(i); nums=[int(x) for x in counts.split()]
        require(name in region_cases and i<8 and variant==abba("B",i) and len(nums)==len(aggregate_fields)+len(fields),"invalid actual region profile inventory")
        key=name,i
        require(key not in region_alloc,"duplicate region profile")
        a=dict(zip(aggregate_fields,nums[:len(aggregate_fields)]));b=dict(zip(fields,nums[len(aggregate_fields):]))
        load,aggregate,vertices,indices=map(int,(load,aggregate,vertices,indices))
        require(min(load,aggregate,vertices,indices)>0,"empty region profile")
        if variant=="A":require(not any(a.values()) and not any(b.values()),"region baseline observer executed")
        else:
            require(a["vertex_bytes"]==vertices*8 and a["index_bytes"]==indices*4 and a["copy_wall_ns"]>0 and a["copy_worker_ns"]>0,"actual region copy payload mismatch")
            require(a["requested"]==a["vertex_bytes"]+a["index_bytes"] and a["old_capacity"]==a["moved_used"]==a["alloc_moves"]==0,"initial region allocation mismatch")
            require(b["quads"]*6==indices and b["vertex_first"]+b["vertex_conflict"]==vertices,"region triangle profile mismatch")
        region_alloc[key]=(variant,load,aggregate,vertices,indices,source,geometry,a,b)
    elif line.startswith("PREVIEW_MESH_WORKER "):
        m=re.fullmatch(r"PREVIEW_MESH_WORKER (\w+) sample=(\d+) layer=(\d+) worker=(\d+) team=(\d+)((?: \d+)+)",line)
        require(m is not None,"invalid worker sample")
        name,i,layer,worker,team,nums=m.groups()
        i,layer,worker,team=map(int,(i,layer,worker,team))
        nums=list(map(int,nums.split()))
        key=(name,i,layer,worker)
        require(key not in worker_records and name in region_cases and i in (1,2,5,6) and layer<2 and worker<4 and 1<=team<=4 and len(nums)==len(worker_fields),"invalid worker inventory")
        row=dict(zip(worker_fields,nums))
        row["team"]=team
        if worker>=team:require(not any(nums),"inactive worker performed work")
        elif row["chunks"]:
            require(0<row["chunks"]<=row["slots"] and row["vertex_bytes"]>0 and row["index_bytes"]>0 and row["last_ns"]>=row["first_ns"] and 0<=row["first_slot"]<=row["last_slot"]<1024,"invalid active worker")
        else:require(not any(nums[2:10]),"empty worker reported payload")
        worker_records[key]=row
    elif line.startswith("PREVIEW_MESH_CLOCK "):
        m=re.fullmatch(r"PREVIEW_MESH_CLOCK samples=(\d+) total_ns=(\d+)",line)
        require(m is not None and clock_ns is None and int(m[1])==4096,"invalid clock measurement")
        clock_ns=int(m[2])/int(m[1])
    elif line.startswith("PREVIEW_MESH_CASE "):
        match = re.fullmatch(r"PREVIEW_MESH_CASE (\w+) chunks=(\d+) blocks=(\d+) mixed=(\d+) solid=(\d+) transparent=(\d+) wet_air=(\d+) hidden_bedrock=(\d+) vertices=(\d+) indices=(\d+) sha=([0-9a-f]{64})", line)
        require(match is not None, "invalid case record")
        case, *counts, sha = match.groups()
        require(case not in cases_seen and case in cases, "duplicate or unknown case")
        record = dict(zip(("chunks", "blocks", "mixed", "solid", "transparent", "wet_air", "hidden_bedrock", "vertices", "indices"), map(int, counts)))
        require(record["chunks"] == 16 and record["blocks"] > 0 and record["vertices"] > 0 and record["indices"] > 0 and record["indices"] % 6 == 0, "empty benchmark case")
        require((record["mixed"] == 0) == (case in ("uniform","uniform_materials","buried")), "invalid mixed case input")
        if case == "mixed":
            require(all(record[k] > 0 for k in ("solid", "transparent", "wet_air", "hidden_bedrock")), "missing explicit material controls")
        if case in ("uniform","uniform_materials"):
            require(record["solid"] > 0 and record["transparent"] > 0, "missing uniform transparent control")
        if case == "uniform_materials":
            require(record["wet_air"]>0 and record["hidden_bedrock"]>0,"missing uniform wet air or bedrock control")
        cases_seen[case] = {**record, "sha": sha}
    elif line.startswith("PREVIEW_MESH_SAMPLE "):
        match = re.fullmatch(r"PREVIEW_MESH_SAMPLE (\w+) cold=([01]) trial=(B) sample=(\d+) variant=([AB]) ns=(\d+) exact=1", line)
        require(match is not None, "invalid benchmark sample")
        case, cold, trial, i, variant, ns = match.groups()
        i, ns, cold = int(i), int(ns), int(cold)
        require(case in cases and i < (36 if case in ('uniform','uniform_materials','buried') else 24) and variant == abba(trial, i) and ns > 0, "invalid ABBA benchmark order")
        key = (case, cold, trial)
        row = samples.setdefault(key, {})
        require(i not in row, "duplicate benchmark sample")
        row[i] = (variant, ns)
    elif line.startswith("PREVIEW_MESH_BANDWIDTH "):
        match = re.fullmatch(r"PREVIEW_MESH_BANDWIDTH sample=(\d+) bytes=(\d+) ns=(\d+)", line)
        require(match is not None, "invalid bandwidth sample")
        i, count, ns = map(int, match.groups())
        require(i < 7 and i not in bw and count == 64 * 1024 * 1024 and ns > 0, "invalid bandwidth measurement")
        bw[i] = count / ns
    elif line.startswith("PREVIEW_MESH_BOUNDARY "):
        match = re.fullmatch(r"PREVIEW_MESH_BOUNDARY kind=(\d+) mode=(\d+) variant=(B) vertices=(\d+) indices=(\d+) exact=1", line)
        require(match is not None, "invalid boundary record")
        kind, mode, variant, vertices, indices = match.groups()
        mode, vertices, indices = map(int, (mode, vertices, indices))
        key = (int(kind), mode, variant)
        require(mode < 9 and key not in boundaries and vertices > 0 and indices > 0 and indices % 6 == 0, "empty or duplicate boundary")
        boundaries[key] = (vertices, indices)
    elif line.startswith("PREVIEW_MESH_CROSS "):
        match = re.fullmatch(r"PREVIEW_MESH_CROSS variant=(B) crossing_quads=(\d+) exact=1", line)
        require(match is not None, "invalid cross-section merge record")
        variant, count = match.groups()
        require(variant not in crossings and int(count) > 0, "missing or duplicate cross-section greedy span")
        crossings[variant] = int(count)
    elif line.startswith("PREVIEW_MESH_TOP "):
        match = re.fullmatch(r"PREVIEW_MESH_TOP maximum_y=(\d+) vertices=(\d+) indices=(\d+) exact=1",line)
        require(match is not None and top is None,"invalid or duplicate top corner record")
        top=tuple(map(int,match.groups()))
        require(top[0]>=384 and top[1]>0 and top[2]>0,"missing top corner geometry")
    elif line.startswith("PREVIEW_MESH_WORLD "):
        match = re.fullmatch(r"PREVIEW_MESH_WORLD trial=(B) sample=(\d+) variant=([AB]) ns=(\d+) vertices=(\d+) indices=(\d+) geometry=1 pixels=1 coordinates=1 source=1 raw_equal=([01]) archive_sha=([0-9a-f]{64}) nbt_sha=([0-9a-f]{64})", line)
        require(match is not None, "invalid actual world record")
        trial, i, variant, ns, vertices, indices, raw_equal, archive_sha, nbt_sha = match.groups()
        i, ns, vertices, indices = map(int, (i, ns, vertices, indices))
        require(i < 8 and (trial, i) not in world and variant == abba(trial, i) and ns > 0 and vertices > 0 and indices > 0, "invalid native region sample")
        world[(trial, i)] = (variant, ns, vertices, indices)
        world_exports[(trial, i)] = (int(raw_equal), archive_sha, nbt_sha)
require(set(cases_seen) == set(cases), "missing benchmark case")
require(set(bw) == set(range(7)) and set(boundaries) == {(kind,i,trial) for kind in (4,5,8) for i in range(9) for trial in trials} and
        set(world) == {(trial, i) for trial in trials for i in range(8)}, "missing bandwidth, boundary, or actual world evidence")
require(top is not None,"missing top corner comparison")
require(set(crossings) == set(trials) and len(set(crossings.values())) == 1, "cross-section greedy span changed")
for kind in (4,5,8):
    for i in range(9):
        require(len({boundaries[(kind,i,trial)] for trial in trials}) == 1, "boundary geometry count changed")
require(lines.count("PREVIEW_MESH_RESULT exact=1") == 1, "native result missing or repeated")
require(lines.count("preview packed vertex keys and expanded triangles verified") == 1, "native reserve check missing")
require(len(samples) == 18, "wrong benchmark groups")
require(set(scratch)=={(case,cold,i) for case in cases for cold in (0,1) for i in range(36 if case in ('uniform','uniform_materials','buried') else 24)},"missing style lookup inventory")
def stats(row, n, trial):
    require(set(row) == set(range(n)), "missing benchmark sample")
    a = [value[1] / 1e6 for value in row.values() if value[0] == "A"]
    b = [value[1] / 1e6 for value in row.values() if value[0] == trial]
    pairs = [((row[i][1] + row[i + 3][1]) / (row[i + 1][1] + row[i + 2][1])) for i in range(0, n, 4)]
    return {"a_ms": a, "b_ms": b, "a_median_ms": median(a), "b_median_ms": median(b), "a_p95_ms": sorted(a)[(95*len(a)+99)//100-1], "b_p95_ms": sorted(b)[(95*len(b)+99)//100-1], "paired_speedup": pairs, "median_pair_speedup": median(pairs)}
results = {}
for trial in trials:
    results[trial] = {}
    for case in cases:
        results[trial][case] = {**cases_seen[case], "warm": {**stats(samples[(case, 0, trial)], (36 if case in ('uniform','uniform_materials','buried') else 24), trial)}, "cold": {**stats(samples[(case, 1, trial)], (36 if case in ('uniform','uniform_materials','buried') else 24), trial)}}
        for cold,label in ((0,"warm"),(1,"cold")):
            row=[v for (c,k,i),v in sorted(scratch.items()) if c==case and k==cold]
            a=[x[1] for x in row if x[0]=="A"];b=[x[1] for x in row if x[0]=="B"]
            require(all(not any(v.values()) for v in a),"baseline observer executed")
            for v in b:
                require(v["quads"]*6==cases_seen[case]["indices"],"quad count mismatch")
                require(v["vertex_first"]+v["vertex_conflict"]==cases_seen[case]["vertices"],"vertex emission count mismatch")
                require(v["vertex_first"]+v["vertex_reuse"]+v["vertex_conflict"]==v["quads"]*4,"vertex lookup count mismatch")
                require(v["probes"]==sum(v[k] for k in ("bounds","no_section","mismatch","match")),"probe count mismatch")
                require(v["first_erase"]+v["row_erase"]<=v["match"] and v["row_accept"]<=v["row_attempt"],"greedy merge inventory mismatch")
                require(v["sampled"]<=v["quads"] and (v["sampled"]>0 or not any(v[k] for k in ("merge_ns","reserve_ns","vertex_ns","index_ns"))),"sample timing mismatch")
                for k in ("vertex","index"):
                    require(v[k+"_moves"]<=v[k+"_grow"] and v[k+"_moved_used"]<=v[k+"_risk"] and v[k+"_initial_ns"]<=v[k+"_alloc_ns"],"allocation inventory mismatch")
            for k in fields[:13]:require(len({v[k] for v in b})==1,"structural inventory changed")
            count=sum(v["sampled"] for v in b)
            results[trial][case][label].update(
                counters={k:median(v[k] for v in b) for k in fields[:17]+fields[22:]},
                sampled_quads=count,
                sampled_ns_per_quad={k:(sum(v[k] for v in b)/count if count else None) for k in fields[18:22]})
require(len({(v[2], v[3]) for v in world.values()}) == 1, "actual aggregate mesh dimensions changed")
root = Path(sys.argv[2])
exports = list(root.glob("preview-mesh-*/export-*.schem"))
require(len(exports) == 8 and len({f.parent for f in exports}) == 1, "missing or duplicate native world export files")
export_dir = exports[0].parent
reference_raw = reference_canonical = None
typed_exports = {}
for trial in trials:
    for i in range(8):
        data = (export_dir / f"export-{trial}-{i}.schem").read_bytes()
        raw = gzip_member(data)
        canonical = canonical_nbt(raw)
        raw_equal, archive_sha, nbt_sha = world_exports[(trial, i)]
        require(hashlib.sha256(data).hexdigest() == archive_sha and hashlib.sha256(raw).hexdigest() == nbt_sha, "actual archived export bytes differ")
        if trial == "B" and i == 0:
            reference_raw, reference_canonical = raw, canonical
        require((raw == reference_raw) == bool(raw_equal), "raw NBT comparison marker differs")
        require(canonical == reference_canonical, "typed NBT export differs beyond compound ordering")
        typed_exports[f"{trial}-{i}"] = {"archive_sha": archive_sha, "nbt_sha": nbt_sha, "raw_equal": bool(raw_equal), "canonical_sha": hashlib.sha256(canonical).hexdigest()}

require(clock_ns is not None and clock_ns>0,"missing clock measurement")
require(len(region_alloc)==len(region_cases)*8,"missing actual region profiles")
require(len(worker_records)==len(region_cases)*4*2*4,"missing worker profiles")
aggregate_results={}
for name in region_cases:
    rows=[region_alloc[(name,i)] for i in range(8)]
    require(len({r[3:7] for r in rows})==1,"actual region source/geometry mismatch")
    d=list(root.glob(f"preview-aggregate-{name}-*"))
    require(len(d)==1,"missing actual region archive")
    level=(d[0]/"level.dat").read_bytes()
    region=list(d[0].rglob("r.0.0.mca"))
    require(len(region)==1 and hashlib.sha256(level+region[0].read_bytes()).hexdigest()==rows[0][5],"actual archived region source hash mismatch")
    a=[r for r in rows if r[0]=="A"];b=[r for r in rows if r[0]=="B"]
    worker_samples=[]
    for i in (1,2,5,6):
        record=region_alloc[(name,i)][7]
        layers=[[worker_records[(name,i,layer,t)] for t in range(4)] for layer in range(2)]
        flat=[q for layer in layers for q in layer]
        for layer in layers:
            require(len({q["team"] for q in layer})==1 and sum(q["slots"] for q in layer)==1024,"parallel iteration inventory mismatch")
            team=layer[0]["team"]
            slot_ranges=sorted((q["slot_begin"],q["slot_end"]) for q in layer if q["slots"])
            require(len(slot_ranges)==team and slot_ranges[0][0]==0 and slot_ranges[-1][1]==1023 and all(slot_ranges[k][1]+1==slot_ranges[k+1][0] for k in range(len(slot_ranges)-1)),"noncontiguous or overlapping static worker ranges")
            for q in layer:
                if q["slots"]:require(q["slot_end"]-q["slot_begin"]+1==q["slots"],"worker iteration count mismatch")
                if q["chunks"]:require(q["slot_begin"]<=q["first_slot"]<=q["last_slot"]<=q["slot_end"],"live slots outside worker assignment")
        for field,aggregate in (("vertex_bytes","vertex_bytes"),("index_bytes","index_bytes"),("copy_ns","copy_worker_ns"),("clear_ns","clear_worker_ns")):
            require(sum(q[field] for q in flat)==record[aggregate],"worker sum does not equal aggregate")
        worker_samples.append({"sample":i,"layers":layers})
    aggregate_results[name]={"worker_samples":worker_samples,"baseline_load_ms":median(r[1] for r in a)/1e6,"baseline_aggregate_ms":median(r[2] for r in a)/1e6,
                            "observer_load_ms":median(r[1] for r in b)/1e6,"observer_aggregate_ms":median(r[2] for r in b)/1e6,
                            "vertices":rows[0][3],"indices":rows[0][4],"geometry_sha":rows[0][6],
                            "aggregate":{k:median(r[7][k] for r in b) for k in aggregate_fields},
                            "chunk_counters":{k:median(r[8][k] for r in b) for k in fields[:17]+fields[22:]}}
output = {"actual_region_allocation":aggregate_results,"clock_ns_per_measurement":clock_ns,"typed_exports": typed_exports, "payload_gb_s": median(bw[i] for i in range(1, 7)), "copy_gb_s_samples": bw, "cases": results, "boundaries": {f"{kind}-{i}-{trial}": v for (kind,i,trial), v in boundaries.items()}, "crossings": crossings, "top": top, "region_load_and_mesh": {trial: {**stats({i: world[(trial,i)] for i in range(8)},8,trial)} for trial in trials}}
print(json.dumps(output, indent=2))
