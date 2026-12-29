import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="preview pool stage ownership and parity")
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--mode", choices=("baseline-check", "retain-check"), required=True)
parser.add_argument("--expect-views", type=int, choices=(1, 2), default=1)
parser.add_argument("--reference", type=Path, required=True)
parser.add_argument("--log", type=Path, required=True)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, *, raw=False, error=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, result
    return result if raw or error else json.loads(result["content"][0]["text"])

max_live_pools = 0
max_gizmos = 0
max_transferred = 0
max_eligible = 0
def check_ownership(stage):
    global max_live_pools, max_gizmos, max_transferred, max_eligible
    assert stage["mode"] == opts.mode
    retain = opts.mode == "retain-check"
    assert stage["retained"] == retain, stage
    before, after = stage["before"], stage["after"]
    live_pools = {p["id"]: p for p in before["pools"] if p["retainable"]}
    eligible = {p["atlas"]: p for p in live_pools.values() if p["atlas_eligible"]}
    max_live_pools = max(max_live_pools, len(live_pools))
    max_gizmos = max(max_gizmos, before["gizmo_count"])
    max_eligible = max(max_eligible, len(eligible))
    assert after["image_count"] == 0, stage
    pools = {p["id"]: p for p in after["pools"]}
    transferred = set(stage["transferred"])
    assert len(transferred) == len(stage["transferred"]) <= 2, stage
    max_transferred = max(max_transferred, len(transferred))
    assert transferred <= set(eligible), stage
    if not retain or not stage["success"]:
        assert not transferred and not pools, stage
    assert {p["atlas"] for p in pools.values()} == transferred, stage
    assert len(pools) == len(transferred), stage
    assert not (set(pools) & {p["id"] for p in before["pools"]}), stage
    for p in pools.values():
        old = eligible[p["atlas"]]
        assert (p["owner"],p["width"],p["height"]) == (old["owner"],old["width"],old["height"]), stage
        assert not p["gbuffers_ready"] and p["shadow_ready"] == 0 and p["shadow_cache"] == 0 and p["sample"] == -1, stage
        assert p["surface_count"] == 1, stage
    old_views = {v["id"]:v for v in before["views"]}
    views = {v["id"]:v for v in after["views"]}
    assert set(views) == set(old_views), stage
    for sid,v in views.items():
        old = old_views[sid]
        assert v["surface"] == old["surface"] and v["dirty"] and v["gizmo_dirty"], stage
        assert (v["gizmo"],v["gizmo_temp"]) == (-1,-1), stage

assert call("get_app_state")["assets_ready"]
start_log = opts.log.stat().st_size
hashes = {}
count = 0
with tempfile.TemporaryDirectory(prefix="minions-preview-pool-") as tmp:
    root = Path(tmp)
    for scene_index in range(2):
        folder = root / f"scene-{scene_index}"
        call("project_action", action="new", folder=str(folder), name=f"pool-{scene_index}")
        cam = call("create_object", type="camera", name="camera")["save_id"]
        other = call("create_object", type="camera", name="other camera")["save_id"]
        cube = call("create_object", type="cube", name="cube", values={"SCA_X":3,"SCA_Y":3,"SCA_Z":3})["save_id"]
        light = call("create_object", type="point_light", name="point", values={
            "POS_X":30,"POS_Y":-20,"POS_Z":80,"LIGHT_RANGE":240,"LIGHT_STRENGTH":3,
        })["save_id"]
        call("camera_look_at", save_id=cam, pos=[0,-230,150],target=[0,0,0])
        call("camera_look_at", save_id=other, pos=[160,-200,100],target=[0,0,0])
        call("add_keyframe", save_id=cube, frame=0, values={"POS_X":0,"TRANSITION":"linear"})
        call("add_keyframe", save_id=cube, frame=10, values={"POS_X":30})
        call("set_environment", sky_time=0, sky_clouds_show=False, ground_show=False)
        if scene_index:
            mirror = call("create_object", type="surface", name="mirror",
                values={"POS_Y":80,"SCA_X":6,"SCA_Y":6,"ROT_X":90})["save_id"]
            call("set_planar_mirror", save_id=mirror, enabled=True, mix=1)
            call("set_render_settings", planar_mirrors=True)
        call("select_timelines", save_ids=[])
        call("set_playback", marker=5,playing=False)
        call("project_action", action="save")
        baseline = call("get_app_state")
        cube_state = call("get_timeline", save_id=cube)
        light_state = call("get_timeline", save_id=light)
        call("capture_viewport",raw=True)
        for renderer in ("quick","standard","realistic"):
            for w,h,frame,camera,transparent in ((64,64,0,cam,False),(320,180,10,other,True),
               (960,540,0,cam,False),(64,64,0,cam,False)):
                response = call("render_camera_frame", raw=True, camera_save_id=camera,
                    renderer=renderer,width=w,height=h,frame=frame,samples=2,
                    remove_background=transparent,profile=True)
                count += 1
                meta = json.loads(response["content"][0]["text"])
                check_ownership(meta["pool_stage"])
                png = base64.b64decode(response["content"][1]["data"],validate=True)
                assert struct.unpack(">II",png[16:24]) == (w,h)
                key = f"{scene_index}:{renderer}:{w}:{h}:{frame}:{transparent}"
                digest = hashlib.sha256(png).hexdigest()
                assert hashes.setdefault(key,digest) == digest
                assert call("get_app_state") == baseline
                assert call("get_timeline",save_id=cube) == cube_state
                assert call("get_timeline",save_id=light) == light_state
        call("render_camera_frame",error=True,camera_save_id=cam,renderer="quick",
            frame=10,width=160,height=96,save_path=tmp)
        count += 1
        assert call("get_app_state") == baseline
        assert call("get_timeline",save_id=cube) == cube_state
        call("capture_viewport",raw=True)
        response = call("render_camera_frame", raw=True, camera_save_id=cam,
            renderer="standard",width=320,height=180,frame=0,samples=2,profile=True)
        count += 1
        check_ownership(json.loads(response["content"][0]["text"])["pool_stage"])
        assert call("get_app_state") == baseline
    # The final project reset exercises native cleanup after retained pools.
    call("project_action", action="new",folder=str(root/"final"),name="final")
    final_cam = call("create_object", type="camera", name="camera")["save_id"]
    response = call("render_camera_frame", raw=True, camera_save_id=final_cam,
        renderer="quick",width=64,height=64,frame=0,samples=1,profile=True)
    count += 1
    check_ownership(json.loads(response["content"][0]["text"])["pool_stage"])

with opts.log.open("rb") as log:
    log.seek(start_log)
    stages = []
    view_hashes = {}
    for line in log:
        if b"Preview pool stage: " in line:
            stages.append(json.loads(line.split(b"Preview pool stage: ",1)[1]))
        if b"Preview viewport hash: " not in line or not stages:
            continue
        view = json.loads(line.split(b"Preview viewport hash: ",1)[1])
        if view["project"] not in ("pool-0","pool-1") or view["marker"] != 5:
            continue
        key = f'{view["project"]}:{view["view"]}:{view["width"]}:{view["height"]}'
        assert len(view["scene"]) == 64 and len(view["gizmo"]) == 64, view
        pixels = [view["scene"],view["gizmo"]]
        assert view_hashes.setdefault(key,pixels) == pixels, (key,view_hashes[key],pixels)
    for scene in ("pool-0","pool-1"):
        for role in (("main","second") if opts.expect_views == 2 else ("main",)):
            assert any(key.startswith(f"{scene}:{role}:") for key in view_hashes), (scene,role,view_hashes)
assert len(stages) == count, (len(stages),count)
last_project = None
for stage in stages:
    check_ownership(stage)
    if stage["project"] != last_project:
        assert not stage["prior_alive"], stage
        last_project = stage["project"]
assert max_live_pools >= opts.expect_views, (max_live_pools,opts.expect_views)
assert max_gizmos > 0, "no live native gizmo surface observed"
assert max_eligible >= opts.expect_views, (max_eligible, opts.expect_views)
assert max_transferred == (opts.expect_views if opts.mode == "retain-check" else 0), max_transferred
if opts.mode == "baseline-check":
    opts.reference.write_text(json.dumps({"previews":hashes,"native_views":view_hashes},sort_keys=True),encoding="utf-8")
else:
    assert json.loads(opts.reference.read_text(encoding="utf-8")) == {"previews":hashes,"native_views":view_hashes}
print(f"preview pool stage {opts.mode}: {count} cleanups, {max_live_pools} live native pools, {max_gizmos} gizmos, {max_transferred} transferred atlases")
