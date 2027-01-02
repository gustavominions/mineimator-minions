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
gate_digests={}
capacity={}
region_cases={}
load_profiles={}
load_fields=["openNs","readNs","scanNs","loadNs","postNs","previewNs","fileBytes","maxWorkerNs","activeWorkers","chunks","compressed","inflated","decompressNs","constructNs","nbtNs","sectionNs","lightNs","paletteNs","biomeNs","sections","stateBytes","skyBytes","blockBytes","indexBytes"]
samples = {}
top = None
bw = {}
boundaries = {}
crossings = {}
world = {}
world_exports = {}
for line in lines:
    if line.startswith("PREVIEW_MESH_PAGE_CAPACITY "):
        m=re.fullmatch(r"PREVIEW_MESH_PAGE_CAPACITY (\w+) cold=(\d) sample=(\d+) bytes=(\d+) pages=(\d+)",line)
        require(m is not None,"invalid page capacity observation")
        name,cold,i,size,pages=m.groups()
        key=name,int(cold),int(i)
        require(key not in capacity and int(size)>0 and int(pages)>0,"invalid page capacity inventory")
        capacity[key]=(int(size),int(pages))
    elif line.startswith("PREVIEW_MESH_LOAD_PROFILE "):
        m=re.fullmatch(r"PREVIEW_MESH_LOAD_PROFILE (\w+) sample=(\d+)((?: \d+)+)",line)
        require(m is not None,"invalid load profile")
        name,i,nums=m.groups();i=int(i);nums=list(map(int,nums.split()))
        require(i in (1,2,5,6) and (name,i) not in load_profiles and len(nums)==len(load_fields),"invalid load profile inventory")
        load_profiles[name,i]=dict(zip(load_fields,nums))
    elif line.startswith("PREVIEW_MESH_PAGED_REGION "):
        m=re.fullmatch(r"PREVIEW_MESH_PAGED_REGION (\w+) sample=(\d+) load_ns=(\d+) aggregate_ns=(\d+) vertices=(\d+) indices=(\d+) allocated=(\d+) pages=(\d+) source=([0-9a-f]{64}) geometry=([0-9a-f]{64})",line)
        require(m is not None,"invalid actual paged region observation")
        name,i,load,aggregate,vertices,indices,allocated,pages,source,geometry=m.groups()
        i,load,aggregate,vertices,indices,allocated,pages=map(int,(i,load,aggregate,vertices,indices,allocated,pages))
        require(name in ("terrain","dense","checker","mixed","sparse","uniform","full_uniform","spread_checker","spread_mixed","weighted") and i<8 and (name,i) not in region_cases and min(load,aggregate,vertices,indices,pages)>0 and allocated>=vertices*8+indices*4,"invalid paged region inventory")
        region_cases[name,i]=(load,aggregate,vertices,indices,allocated,pages,source,geometry)
    elif line.startswith("PREVIEW_MESH_GATE_DIGEST "):
        m=re.fullmatch(r"PREVIEW_MESH_GATE_DIGEST ([\w-]+) ([0-9a-f]{64})",line)
        require(m is not None and m[1] not in gate_digests,"invalid cross-binary digest")
        gate_digests[m[1]]=m[2]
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

require(set(gate_digests)=={f'boundary-{k}-{m}' for k in (4,5,8) for m in range(9)}|{'top','cross','world'},"missing cross-binary digest")
require(set(capacity)=={(case,cold,i) for case in cases for cold in (0,1) for i in range(36 if case in ("uniform","uniform_materials","buried") else 24)},"missing page capacity observations")
for trial in trials:
    for name in cases:
        for mode,cold in (("warm",0),("cold",1)):
            rows=[v for (c,k,_),v in capacity.items() if c==name and k==cold]
            require(all(v[0]>=cases_seen[name]["vertices"]*8+cases_seen[name]["indices"]*4 for v in rows),"insufficient output storage")
            results[trial][name][mode].update(capacity_bytes=median(v[0] for v in rows),used_pages=median(v[1] for v in rows))
require(len(region_cases)==80 and len(load_profiles)==40,"missing actual region/profile rows")
paged_regions={}
for name in ("terrain","dense","checker","mixed","sparse","uniform","full_uniform","spread_checker","spread_mixed","weighted"):
    rows=[region_cases[name,i] for i in range(8)]
    require(len({r[2:4]+r[6:] for r in rows})==1,"actual region parity mismatch")
    d=list(root.glob(f"preview-aggregate-{name}-*"));require(len(d)==1,"missing actual region archive")
    level=(d[0]/"level.dat").read_bytes()
    region=list(d[0].rglob("r.0.0.mca"))
    require(len(region)==1 and hashlib.sha256(level+region[0].read_bytes()).hexdigest()==rows[0][6],"actual archived region source hash mismatch")
    file_data=region[0].read_bytes()
    compressed=inflated=chunks=0
    for slot in range(1024):
        sector=int.from_bytes(file_data[slot*4:slot*4+3],"big")
        if not sector:continue
        off=sector*4096
        length=int.from_bytes(file_data[off:off+4],"big")
        require(file_data[off+4]==2 and length>1 and off+4+length<=len(file_data),"unexpected fixture compression")
        payload=file_data[off+5:off+4+length]
        raw=zlib.decompress(payload)
        compressed+=len(payload);inflated+=len(raw);chunks+=1
    profiles=[load_profiles[name,i] for i in (1,2,5,6)]
    for i,p in zip((1,2,5,6),profiles):
        require((p["compressed"],p["inflated"],p["chunks"],p["fileBytes"])==(compressed,inflated,chunks,len(file_data)),"actual compressed/inflated payload mismatch")
        require(sum(p[k] for k in ("openNs","readNs","scanNs","loadNs","postNs","previewNs"))<=rows[i][0],"load phase timing exceeds outer timer")
        require(0<p["activeWorkers"]<=chunks and p["maxWorkerNs"]<=p["loadNs"],"invalid worker wall")
        require(p["nbtNs"]+p["sectionNs"]<=p["constructNs"] and p["lightNs"]+p["paletteNs"]+p["biomeNs"]<=p["sectionNs"],"nested timing invalid")
        require(p["sections"]>0 and p["stateBytes"]==p["sections"]*4096 and p["skyBytes"]+p["blockBytes"]<=p["stateBytes"] and p["indexBytes"]<=p["sections"]*8192,"section byte inventory invalid")
    a=[rows[i] for i in (0,3,4,7)];b=[rows[i] for i in (1,2,5,6)]
    load_summary={"baseline_ms":median(r[0] for r in a)/1e6,"observed_ms":median(r[0] for r in b)/1e6,"profiles":profiles,"median":{k:median(p[k] for p in profiles) for k in load_fields}}
    paged_regions[name]={"load_profile":load_summary,"load_ms":median(r[0] for r in rows)/1e6,"aggregate_ms":median(r[1] for r in rows)/1e6,"total_ms":median(r[0]+r[1] for r in rows)/1e6,
                         "vertices":rows[0][2],"indices":rows[0][3],"capacity_bytes":median(r[4] for r in rows),"used_pages":median(r[5] for r in rows),"source":rows[0][6],"geometry":rows[0][7]}
output = {"paged_regions":paged_regions,"gate_digests":gate_digests,"typed_exports": typed_exports, "payload_gb_s": median(bw[i] for i in range(1, 7)), "copy_gb_s_samples": bw, "cases": results, "boundaries": {f"{kind}-{i}-{trial}": v for (kind,i,trial), v in boundaries.items()}, "crossings": crossings, "top": top, "region_load_and_mesh": {trial: {**stats({i: world[(trial,i)] for i in range(8)},8,trial)} for trial in trials}}
print(json.dumps(output, indent=2))
