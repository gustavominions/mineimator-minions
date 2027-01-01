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

keys = {(c,t) for c in range(3) for t in range(2)}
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
    for t in range(2):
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
    wall,measured,residual = (median(samples[c,t][i] for t in (0,)) for i in (2,3,4))
    print(f"PACK_RELOAD_PROFILE case={c} count={n} wall_ms={wall:.3f} measured_ms={measured:.3f} residual_ms={residual:.3f} inventory={inventory}")
    ranked = sorted(PARTS,key=lambda p:median(parts[c,t,p][2] for t in (0,)),reverse=True)
    for name in ranked:
        inclusive = median(parts[c,t,name][1] for t in (0,))
        exclusive = median(parts[c,t,name][2] for t in (0,))
        print(f"PACK_RELOAD_BREAKDOWN case={c} stage={name} inclusive_ms={inclusive:.3f} exclusive_ms={exclusive:.3f}")
print("PACK_RELOAD_PROFILE verified six legacy reloads; timing only trial0; no candidate comparison")

INTERVALS=("popup_enter","load_to_ready","ready_to_next","next_to_fixture")
ACTIVITIES=("work","ui_step","ui_draw","submit","present","end_frame","timer_gap")
episode_intervals={}
episode_activities={}
episode_calls={}
episode_states={}
patterns=(
    (re.compile(r"PACK_EPISODE_INTERVAL case=(\d+) trial=(\d+) interval=(\w+) wall_ns=(\d+) residual_ns=(\d+)"),episode_intervals,1),
    (re.compile(r"PACK_EPISODE_ACTIVITY case=(\d+) trial=(\d+) interval=(\w+) name=(\w+) ns=(\d+)"),episode_activities,2),
    (re.compile(r"PACK_EPISODE_CALLS case=(\d+) trial=(\d+) name=(\w+) count=(\d+)"),episode_calls,1),
    (re.compile(r"PACK_EPISODE_STATE case=(\d+) trial=(\d+) wall_ns=(\d+) requested_timer_ns=(\d+) reduced_motion=(\d+) popup_loading=(\d+) popup_hide=(\d+)"),episode_states,0),
)
for line in open(sys.argv[1],encoding="utf-8-sig",errors="replace"):
    for pattern,table,names in patterns:
        if match:=pattern.fullmatch(line.strip()):
            c,t,*rest=match.groups()
            key=(int(c),int(t),*rest[:names])
            assert key not in table
            table[key]=tuple(map(int,rest[names:]))
            break
assert set(episode_intervals)=={(*key,row) for key in keys for row in INTERVALS}
assert set(episode_activities)=={(*key,row,col) for key in keys for row in INTERVALS for col in ACTIVITIES}
assert set(episode_calls)=={(*key,col) for key in keys for col in ACTIVITIES}
assert set(episode_states)==keys
for key in keys:
    wall,requested,reduced,loading,hide=episode_states[key]
    assert reduced in (0,1) and loading in (0,1) and hide in (0,1)
    assert wall>=samples[key][2]
    assert sum(episode_intervals[(*key,row)][0] for row in INTERVALS)==wall
    assert all(episode_calls[(*key,col)][0]>0 for col in ACTIVITIES)
    work=sum(episode_activities[(*key,row,"work")][0] for row in INTERVALS)
    assert work>=samples[key][3]
    for row in INTERVALS:
        elapsed,residual=episode_intervals[(*key,row)]
        assert elapsed==residual+sum(episode_activities[(*key,row,col)][0] for col in ACTIVITIES)
    print(f"PACK_EPISODE_VERIFIED case={key[0]} trial={key[1]} reduced_motion={reduced} popup_loading={loading} popup_hide={hide} requested_timer_ms={requested/1e6:.3f} extra_work_clock_ms={(work-samples[key][3])/1e6:.3f}")
for c in range(3):
    for row in INTERVALS:
        wall,residual=(median(episode_intervals[c,t,row][i] for t in (0,)) for i in (0,1))
        values=" ".join(f"{col}_ms={median(episode_activities[c,t,row,col][0] for t in (0,)):.3f}" for col in ACTIVITIES)
        print(f"PACK_EPISODE_BREAKDOWN case={c} interval={row} wall_ms={wall:.3f} residual_ms={residual:.3f} {values}")
print("PACK_EPISODE verified six causal interval ledgers; timing only trial0; no candidate comparison")

ROLES=("main","second","library","resource","bench","other")
viewcounts={}
viewimages={}
viewcompare={}
for line in open(sys.argv[1],encoding="utf-8-sig",errors="replace"):
    line=line.strip()
    if m:=re.fullmatch(r"PACK_VIEW_COUNT case=(\d+) trial=(\d+) interval=(\d+) role=(\w+) calls=(\d+) ns=(\d+) captured=(\d+) changed=(\d+)",line):
        c,t,row,role,*values=m.groups();key=(int(c),int(t),int(row),role)
        assert key not in viewcounts
        viewcounts[key]=tuple(map(int,values))
    elif m:=re.fullmatch(r"PACK_VIEW_IMAGE case=(\d+) trial=(\d+) interval=(\d+) role=(\w+) edge=(\w+) width=(\d+) height=(\d+) renderer=(-?\d+) camera=(-?\d+) marker=(-?\d+\.\d+) samples=(-?\d+) complete=([01]) varied=([01]) hash=([0-9a-f]{64})",line):
        c,t,row,role,edge,w,h,r,cam,marker,samples_,complete,varied,digest=m.groups()
        key=(int(c),int(t),int(row),role,edge)
        assert key not in viewimages
        viewimages[key]=(int(w),int(h),int(r),int(cam),float(marker),int(samples_),int(complete),int(varied),digest)
    elif m:=re.fullmatch(r"PACK_VIEW_COMPARE case=(\d+) pair=([01]) equal=([01]) varied=([01]) same_camera=([01]) same_size=([01]) same_renderer=([01]) complete=([01]) switched=([01]) playback_advanced=([01])",line):
        c,*values=map(int,m.groups())
        assert c not in viewcompare
        viewcompare[c]=tuple(values)
assert set(viewcounts)=={(c,t,row,role) for c,t in keys for row in range(4) for role in ROLES}
expected_images=set()
for key,(calls,ns,captured,changed) in viewcounts.items():
    c,t,row,role=key
    assert calls>=captured>=changed>=0
    assert not captured if t==0 or row<2 else True
    if captured:expected_images.update((*key,edge) for edge in ("first","last"))
assert set(viewimages)==expected_images
assert set(viewcompare)=={0,1,2}
for c in range(3):
    pair,equal,varied,same_camera,same_size,same_renderer,complete,switched,advanced=viewcompare[c]
    a=viewimages.get((c,1,2,"main","last"));b=viewimages.get((c,1,3,"main","first"))
    assert pair==bool(a and b)
    if pair:
        assert same_size==(a[:2]==b[:2])
        assert equal==(same_size and a[8]==b[8])
        assert varied==(a[7] and b[7])
        assert same_camera==(a[3]==b[3]) and same_renderer==(a[2]==b[2])
        assert complete==(a[6] and b[6])
    if c<2:assert not switched and not advanced
    else:assert pair and varied and not equal and not same_camera and same_size and same_renderer and switched and advanced
    for row in range(4):
        print("PACK_VIEW_TIMING case=%d interval=%d "%(c,row)+" ".join(f"{role}_calls={viewcounts[c,0,row,role][0]} {role}_ms={viewcounts[c,0,row,role][1]/1e6:.3f}" for role in ROLES))
    print(f"PACK_VIEW_DIAGNOSTIC case={c} captured_pair={pair} byte_hash_equal={equal} varied={varied} same_camera={same_camera} same_size={same_size} same_renderer={same_renderer} complete={complete} switched={switched} playback_advanced={advanced}; readback trial1 excluded from timing")
print("PACK_VIEW verified six reloads and native camera/playback positive control; no candidate comparison")
