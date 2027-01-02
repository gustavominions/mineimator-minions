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
cases = ("dense", "terrain", "sparse", "checker", "mixed", "uniform", "uniform_materials")
trials = "B"

def abba(trial, i):
    return trial if i % 4 in (1, 2) else "A"
cases_seen = {}
samples = {}
phases = {}
bw = {}
boundaries = {}
crossings = {}
world = {}
world_exports = {}
for line in lines:
    if line.startswith("PREVIEW_MESH_CASE "):
        match = re.fullmatch(r"PREVIEW_MESH_CASE (\w+) chunks=(\d+) blocks=(\d+) mixed=(\d+) solid=(\d+) transparent=(\d+) wet_air=(\d+) hidden_bedrock=(\d+) vertices=(\d+) indices=(\d+) sha=([0-9a-f]{64})", line)
        require(match is not None, "invalid case record")
        case, *counts, sha = match.groups()
        require(case not in cases_seen and case in cases, "duplicate or unknown case")
        record = dict(zip(("chunks", "blocks", "mixed", "solid", "transparent", "wet_air", "hidden_bedrock", "vertices", "indices"), map(int, counts)))
        require(record["chunks"] == 16 and record["blocks"] > 0 and record["vertices"] > 0 and record["indices"] > 0 and record["indices"] % 6 == 0, "empty benchmark case")
        require((record["mixed"] == 0) == (case in ("uniform","uniform_materials")), "invalid mixed case input")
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
        require(case in cases and i < (36 if case in ('uniform','uniform_materials') else 24) and variant == abba(trial, i) and ns > 0, "invalid ABBA benchmark order")
        key = (case, cold, trial)
        row = samples.setdefault(key, {})
        require(i not in row, "duplicate benchmark sample")
        row[i] = (variant, ns)
    elif line.startswith("PREVIEW_MESH_PHASE "):
        match = re.fullmatch(r"PREVIEW_MESH_PHASE (\w+) cold=([01]) trial=(B) sample=(\d+) variant=([AB]) prep_ns=(\d+) face_ns=(\d+) triangle_ns=(\d+) inspect_ns=(\d+) face_bytes=(\d+) dead_face_bytes=(\d+) vertex_bytes=(\d+) dead_vertex_bytes=(\d+) scan_pairs=(\d+) mixed_scan_pairs=(\d+) uniform_external_probes=(\d+) uniform_internal_probes=(\d+)", line)
        require(match is not None, "invalid benchmark stage record")
        case, cold, trial, i, variant, *values = match.groups()
        i, cold = int(i), int(cold)
        require((case in cases and i < (36 if case in ('uniform','uniform_materials') else 24) or case == "world" and cold == 0 and i < 8) and variant == abba(trial, i), "invalid benchmark stage order")
        record = dict(zip(("prep_ns", "face_ns", "triangle_ns", "inspect_ns", "face_bytes", "dead_face_bytes", "vertex_bytes", "dead_vertex_bytes", "scan_pairs", "mixed_scan_pairs", "uniform_external_probes", "uniform_internal_probes"), map(int, values)))
        require(all(record[k] > 0 for k in ("prep_ns", "face_ns", "triangle_ns", "face_bytes", "vertex_bytes")) and record["dead_face_bytes"] <= record["face_bytes"] and record["dead_vertex_bytes"] <= record["vertex_bytes"], "invalid benchmark stage work")
        key = (case, cold, trial)
        row = phases.setdefault(key, {})
        require(i not in row, "duplicate stage record")
        row[i] = (variant, record)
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
require(set(crossings) == set(trials) and len(set(crossings.values())) == 1, "cross-section greedy span changed")
for kind in (4,5,8):
    for i in range(9):
        require(len({boundaries[(kind,i,trial)] for trial in trials}) == 1, "boundary geometry count changed")
require(lines.count("PREVIEW_MESH_RESULT exact=1") == 1, "native result missing or repeated")
require(lines.count("preview packed vertex keys and expanded triangles verified") == 1, "native reserve check missing")
require(len(samples) == 14, "wrong benchmark groups")
def stats(row, n, trial):
    require(set(row) == set(range(n)), "missing benchmark sample")
    a = [value[1] / 1e6 for value in row.values() if value[0] == "A"]
    b = [value[1] / 1e6 for value in row.values() if value[0] == trial]
    pairs = [((row[i][1] + row[i + 3][1]) / (row[i + 1][1] + row[i + 2][1])) for i in range(0, n, 4)]
    return {"a_ms": a, "b_ms": b, "a_median_ms": median(a), "b_median_ms": median(b), "a_p95_ms": sorted(a)[(95*len(a)+99)//100-1], "b_p95_ms": sorted(b)[(95*len(b)+99)//100-1], "paired_speedup": pairs, "median_pair_speedup": median(pairs)}
def phase_stats(row, n, trial):
    require(set(row) == set(range(n)), "missing stage samples")
    out = {}
    for key in ("prep_ns", "face_ns", "triangle_ns", "inspect_ns"):
        out[key] = {ab: median(v[key] for variant, v in row.values() if variant == ab) / 1e6 for ab in ("A", trial)}
    for key in ("face_bytes", "dead_face_bytes", "vertex_bytes", "dead_vertex_bytes", "scan_pairs", "mixed_scan_pairs", "uniform_external_probes", "uniform_internal_probes"):
        values = {v[key] for _, v in row.values()}
        require(len(values) == 1, "allocated or dead scratch bytes changed across unchanged geometry")
        out[key] = values.pop()
    require(out["scan_pairs"] >= out["mixed_scan_pairs"], "invalid scan inventory")
    out["baseline_uniform_probes"]=out["uniform_external_probes"]+out["uniform_internal_probes"]
    out["candidate_uniform_probes"]=out["uniform_external_probes"]
    out["mixed_scan_aos_span_bytes"] = out["mixed_scan_pairs"] * 24
    out["mixed_scan_pair_span_bytes"] = out["mixed_scan_pairs"] * 8
    return out
require(len(phases) == 15, "wrong phase inventory")
results = {}
for trial in trials:
    results[trial] = {}
    for case in cases:
        results[trial][case] = {**cases_seen[case], "warm": {**stats(samples[(case, 0, trial)], (36 if case in ('uniform','uniform_materials') else 24), trial), "stages": phase_stats(phases[(case, 0, trial)],(36 if case in ('uniform','uniform_materials') else 24),trial)}, "cold": {**stats(samples[(case, 1, trial)], (36 if case in ('uniform','uniform_materials') else 24), trial), "stages": phase_stats(phases[(case, 1, trial)],(36 if case in ('uniform','uniform_materials') else 24),trial)}}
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

output = {"typed_exports": typed_exports, "payload_gb_s": median(bw[i] for i in range(1, 7)), "copy_gb_s_samples": bw, "cases": results, "boundaries": {f"{kind}-{i}-{trial}": v for (kind,i,trial), v in boundaries.items()}, "crossings": crossings, "region_load_and_mesh": {trial: {**stats({i: world[(trial,i)] for i in range(8)},8,trial), "summed_chunk_stages": phase_stats(phases[("world",0,trial)],8,trial)} for trial in trials}}
print(json.dumps(output, indent=2))
