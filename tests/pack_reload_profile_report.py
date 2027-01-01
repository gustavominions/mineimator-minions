import re
import statistics
import sys

PARTS = ("action", "load_start", "render_textures", "unzip", "model", "blocks", "block_json",
         "block_models", "block_diffuse", "block_material", "block_normal", "items", "item_diffuse",
         "item_material", "item_normal", "particles", "misc", "cache_snapshot_enqueue", "done",
         "colors", "page_upload", "rebind", "next", "unknown")
COUNTERS = ("model_entries", "model_sources", "model_defaults", "block_entries", "item_entries")
samples = {}
parts = {}
counts = {}
verified = set()
sample_pattern = re.compile(r"PACK_RELOAD_SAMPLE case=(\d+) trial=(\d+) count=(\d+) rectangular=(\d+) wall_ns=(\d+) measured_ns=(\d+) residual_ns=(\d+)")
part_pattern = re.compile(r"PACK_RELOAD_PART case=(\d+) trial=(\d+) name=(\w+) calls=(\d+) inclusive_ns=(\d+) exclusive_ns=(\d+)")
count_pattern = re.compile(r"PACK_RELOAD_COUNT case=(\d+) trial=(\d+) name=(\w+) count=(\d+)")
verified_pattern = re.compile(r"PACK_RELOAD_VERIFIED case=(\d+) trial=(\d+) exact raw map geometry history and complete renders")

for line in open(sys.argv[1], encoding="utf-8-sig", errors="replace"):
    line = line.strip()
    if match := sample_pattern.fullmatch(line):
        c,t,n,rect,wall,measured,residual = map(int,match.groups())
        assert (c,t) not in samples
        samples[c,t] = n,rect,wall,measured,residual
    elif match := part_pattern.fullmatch(line):
        c,t,name,calls,inc,exc = match.groups()
        key = int(c),int(t),name
        assert key not in parts
        parts[key] = int(calls),int(inc),int(exc)
    elif match := count_pattern.fullmatch(line):
        c,t,name,n = match.groups()
        key = int(c),int(t),name
        assert key not in counts
        counts[key] = int(n)
    elif match := verified_pattern.fullmatch(line):
        key = tuple(map(int,match.groups()))
        assert key not in verified
        verified.add(key)

keys = {(c,t) for c in range(3) for t in range(3)}
assert set(samples)==verified==keys
assert set(parts)=={(*key,p) for key in keys for p in PARTS}
assert set(counts)=={(*key,n) for key in keys for n in COUNTERS}
for c in range(3):
    n,rect,*_ = samples[c,0]
    assert (n==rect==1) if c==0 else (64<=n<=128 and rect==n) if c==1 else (n==8 and rect==0)
    inventory = {name:counts[c,0,name] for name in COUNTERS}
    assert inventory["model_sources"]==n
    assert inventory["model_entries"]==n+inventory["model_defaults"]
    assert inventory["model_defaults"]>0 and inventory["block_entries"]>0 and inventory["item_entries"]>0
    for t in range(3):
        nn,rr,wall,measured,residual = samples[c,t]
        assert (nn,rr)==(n,rect) and wall>0 and measured>0 and measured+residual==wall
        assert {name:counts[c,t,name] for name in COUNTERS}==inventory
        total = 0
        for part in PARTS:
            calls,inc,exc = parts[c,t,part]
            assert calls==(0 if part=="unknown" else 1) and inc>=exc>=0
            total+=exc
        assert total==measured
    median = lambda values: statistics.median(values)/1e6
    wall,measured,residual = (median(samples[c,t][i] for t in range(3)) for i in (2,3,4))
    print(f"PACK_RELOAD_PROFILE case={c} count={n} wall_ms={wall:.3f} measured_ms={measured:.3f} residual_ms={residual:.3f} inventory={inventory}")
    ranked = sorted(PARTS,key=lambda p:median(parts[c,t,p][2] for t in range(3)),reverse=True)
    for name in ranked:
        inclusive = median(parts[c,t,name][1] for t in range(3))
        exclusive = median(parts[c,t,name][2] for t in range(3))
        print(f"PACK_RELOAD_BREAKDOWN case={c} stage={name} inclusive_ms={inclusive:.3f} exclusive_ms={exclusive:.3f}")
print("PACK_RELOAD_PROFILE verified nine legacy reloads; no candidate comparison")
