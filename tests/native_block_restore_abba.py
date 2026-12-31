import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import re
import statistics
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--flag", required=True, type=Path)
parser.add_argument("--editor-log", required=True, type=Path)
parser.add_argument("--reference",required=True,type=Path)
opts = parser.parse_args()
expected=json.loads(opts.reference.read_text(encoding="utf-8"))
observed={}
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])

def mode(candidate):
    if candidate:
        opts.flag.write_text("candidate\n", encoding="ascii")
    else:
        opts.flag.unlink(missing_ok=True)

def counters():
    text = opts.editor_log.read_text(encoding="utf-8", errors="replace")
    return [tuple(map(int,m)) for m in re.findall(r"BLOCK_RESTORE_ABBA\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)",text)]

def snapshot(ids):
    result=call("get_timelines",save_ids=ids,include_keyframes=False,include_children=False)
    assert result["count"]==len(ids) and [t["save_id"] for t in result["timelines"]]==ids
    return result["timelines"]

def render(candidate,camera,frame,renderer,width,height,render_pass):
    before=len(counters())
    started=time.perf_counter()
    reply=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,renderer=renderer,
               width=width,height=height,samples=1,profile=True,remove_background=True,render_pass=render_pass)
    elapsed=(time.perf_counter()-started)*1000
    png=base64.b64decode(reply["content"][1]["data"],validate=True)
    assert png[:8]==b"\x89PNG\r\n\x1a\n"
    assert int.from_bytes(png[16:20],"big")==width and int.from_bytes(png[20:24],"big")==height
    meta=json.loads(reply["content"][0]["text"])
    logs=counters()
    assert len(logs)==before+1,(before,logs[-5:])
    current,calls,potential,skipped,water,reflective,empty,keepwater=logs[-1]
    assert current==int(candidate) and skipped==(potential if candidate else 0),logs[-1]
    assert 0<=potential<=6*(calls-water-empty) and 0<=reflective<=water and keepwater<=calls-water-empty,logs[-1]
    return {"frame":frame,"render_ms":meta["timing_ms"]["render"],"total_ms":meta["timing_ms"]["total"],
            "wall_ms":elapsed,"pass_ms":meta.get("render_pass_ms",{}),"full_calls":calls,
            "potential_skips":potential,"skipped":skipped,"water_fallback":water,"reflective_water":reflective,
            "empty_fallback":empty,"kept_is_water":keepwater,"png_sha256":hashlib.sha256(png).hexdigest()}

def abba(label,camera,renderer,width,height,frames,render_pass,ids,reflection=None):
    reference={}
    reports=[]
    workload_key=f"{label}:{renderer}:{render_pass}:{width}x{height}"
    assert workload_key in expected,workload_key
    for candidate in (False,True,True,False):
        mode(candidate)
        render(candidate,camera,0,renderer,width,height,render_pass)
        samples=[]
        for frame in frames:
            call("set_playback",marker=frame,playing=False)
            state=snapshot(ids)
            sample=render(candidate,camera,frame,renderer,width,height,render_pass)
            assert snapshot(ids)==state
            pose=hashlib.sha256(json.dumps(state,sort_keys=True,separators=(",",":")).encode()).hexdigest()
            sample["pose_sha256"]=pose
            key=(pose,sample["png_sha256"])
            assert sample["png_sha256"]==expected[workload_key][str(frame)], (workload_key,frame,sample["png_sha256"],expected[workload_key][str(frame)])
            if frame in reference:
                assert reference[frame]==key,(label,renderer,render_pass,candidate,frame,key,reference[frame])
            else:
                reference[frame]=key
            if reflection is not None:
                assert sample["water_fallback"]>0,(label,renderer,render_pass,sample)
                if reflection:
                    assert sample["reflective_water"]>0,sample
                else:
                    assert sample["reflective_water"]==0,sample
            if render_pass=="combined" and renderer!="quick":
                assert sample["potential_skips"]>0 and sample["kept_is_water"]>0,sample
            samples.append(sample)
        reports.append({"candidate":candidate,"samples":samples,
            "render_median_ms":statistics.median(s["render_ms"] for s in samples),
            "total_median_ms":statistics.median(s["total_ms"] for s in samples)})
    if renderer!="quick" and render_pass in ("combined","material"):
        assert reference[0][1]!=reference[10][1],(label,renderer,render_pass,reference)
    observed[workload_key]={str(frame):values[1] for frame,values in reference.items()}
    assert observed[workload_key]==expected[workload_key]
    print(json.dumps({"workload":label,"renderer":renderer,"render_pass":render_pass,"width":width,
                      "height":height,"reports":reports},sort_keys=True),flush=True)
    mode(False)
    return reports

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="native-palette-abba-") as tmp:
    scene = Path(tmp) / "scene"
    call("project_action", action="new", name="block-palette", folder=str(scene))
    call("set_environment", ground_show=False, sky_clouds_show=False, wind=False, sky_time=50)
    camera = call("create_object", type="camera", name="camera")["save_id"]
    environment = call("create_object", type="environment", name="palette controls")["save_id"]
    for frame, grass, foliage, oak in ((0,"#24A044","#35B050","#30A040"), (10,"#D03824","#B04020","#CF5025")):
        call("set_timeline_values", save_id=environment, frame=frame, values={
             "ENV_BIOME":"custom", "ENV_GRASS_COLOR":grass,
             "ENV_FOLIAGE_COLOR":foliage, "ENV_LEAVES_OAK_COLOR":oak,
             "ENV_GROUND_SHOW":False, "ENV_SKY_CLOUDS_SHOW":False, "ENV_WIND":False,
             "ENV_SKY_TIME":50, "TRANSITION":"linear"})
    seed_ids = []
    names = ("grass_block","oak_leaves","glass","stone","water")
    for i,name in enumerate(names):
        result = call("create_object", type="block", name=name, block_name=name,
                values={"POS_X":(i-2)*20,"POS_Y":0,"POS_Z":8})
        assert result["type"].lower()=="block", result
        seed_ids.append(result["save_id"])
        for frame in (0,10):
            call("set_timeline_values",save_id=result["save_id"],frame=frame,
                 values={"POS_X":(i-2)*20,"POS_Y":0,"POS_Z":8,
                         "ROUGHNESS":.2+i*.12 if frame==0 else .8-i*.1,
                         "METALLIC":.05*i if frame==0 else .45+i*.05,
                         "EMISSIVE":.04*i if frame==0 else .18+i*.04,
                         "NORMAL_STRENGTH":.5+i*.1 if frame==0 else 1.0,
                         "ALPHA":.75 if name=="glass" else 1.0,"TRANSITION":"linear"})
    call("camera_look_at", save_id=camera, pos=[0,-110,70], target=[0,0,8])
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    seed = Path(saved["path"])
    original = seed.read_bytes()
    doc = json.loads(original)
    by_id = {t["id"]:t for t in doc["timelines"]}
    for sid,name in zip(seed_ids,names):
        assert by_id[sid]["block"]["name"] == name
    assert by_id[environment]["keyframes"]["0"]["ENV_BIOME"]=="custom"
    assert by_id[environment]["keyframes"]["0"]["ENV_GRASS_COLOR"] != by_id[environment]["keyframes"]["10"]["ENV_GRASS_COLOR"]
    ids=seed_ids+[environment]
    reports=[]
    reports.extend(abba("small mixed blocks",camera,"quick",320,180,(0,5,10,5),"combined",ids))
    for reflection in (False,True):
        variant=copy.deepcopy(doc)
        variant["render"]["materials"]["water_reflections"]=reflection
        variant["render"]["materials"]["water_roughness"]=.37
        path=scene/f"water-{int(reflection)}.miproject"
        path.write_text(json.dumps(variant,ensure_ascii=False),encoding="utf-8")
        assert call("project_action",action="open",path=str(path))["loaded"]
        deadline=time.monotonic()+30
        while not call("get_app_state")["assets_ready"]:
            assert time.monotonic()<deadline
            time.sleep(.05)
        saved=call("project_action",action="save")
        assert saved["saved"]
        assert json.loads(Path(saved["path"]).read_text(encoding="utf-8"))["render"]["materials"]["water_reflections"]==reflection
        for renderer in ("standard","realistic"):
            reports.extend(abba(f"water reflections {reflection}",camera,renderer,320,180,(0,10,5,0),
                                "combined",ids,reflection if renderer=="realistic" else None))
        for render_pass in ("material","roughness","metallic","emissive"):
            reports.extend(abba(f"water material {reflection}",camera,"realistic",320,180,(0,10),
                                render_pass,ids))
    dense=copy.deepcopy(doc)
    root_parent=by_id[seed_ids[0]]["parent"]
    first_index=max(t["parent_tree_index"] for t in by_id.values() if t["parent"]==root_parent)+1
    for i in range(508):
        source=seed_ids[i%4]
        record=copy.deepcopy(by_id[source])
        sid=f"P{i:015X}"
        assert sid not in by_id
        record.update(id=sid,name=f"{names[i%4]} {i}",parent_tree_index=first_index+i)
        for values in record["keyframes"].values():
            values["POS_X"]=((i%24)-11.5)*20
            values["POS_Y"]=(i//24+1)*20
            values["POS_Z"]=8
        dense["timelines"].append(record)
    large=scene/"dense.miproject"
    large.write_text(json.dumps(dense,ensure_ascii=False),encoding="utf-8")
    assert call("project_action",action="open",path=str(large))["loaded"]
    deadline=time.monotonic()+30
    while not call("get_app_state")["assets_ready"]:
        assert time.monotonic()<deadline
        time.sleep(.05)
    assert call("get_app_state")["timeline_count"]==len(dense["timelines"])
    call("camera_look_at",save_id=camera,pos=[0,-470,420],target=[0,210,8])
    call("set_playback",marker=0,playing=False)
    # Actual 512 non-water blocks and one water block; sample representative authored material states.
    dense_ids=ids+["P000000000000000","P0000000000000FE","P0000000000001FB"]
    for renderer in ("standard","realistic"):
        reports.extend(abba("512 mixed visible blocks + water",camera,renderer,320,180,(0,5,10,5,0,10),
                            "combined",dense_ids))
        if renderer=="standard":
            reports.extend(abba("512 mixed visible blocks + water high resolution",camera,renderer,960,540,(0,10,0,10),
                                "combined",dense_ids))
    reports.extend(abba("512 mixed visible blocks material output",camera,"realistic",320,180,(0,10),
                        "material",dense_ids))
    assert any(s["empty_fallback"]>0 for r in reports for s in r["samples"]), "empty/no-group fallback not exercised"
    assert any(s["kept_is_water"]>0 for r in reports for s in r["samples"]), "first IS_WATER omission not exercised"
    assert seed.read_bytes()==original
assert observed==expected, (list(observed),list(expected))
print("native combined palette and block restore exact prior PNG ABBA passed",flush=True)
