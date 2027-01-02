import argparse
import base64
import gzip
import hashlib
import json
import os
import platform
import statistics
import struct
import time
import urllib.request
from pathlib import Path

from mcp_world_export import be, compound, number, text, nlist, root

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
parser.add_argument("--project-root",required=True,type=Path)
parser.add_argument("--revision",required=True)
parser.add_argument("--graphics",required=True)
opts=parser.parse_args()
out=opts.output_directory
out.mkdir(parents=True,exist_ok=True)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
serial=0


def request(calls):
    global rid
    batch=[]
    for name,args in calls:
        rid+=1
        batch.append({"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}})
    payload=batch[0] if len(batch)==1 else batch
    req=urllib.request.Request(url,json.dumps(payload).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    start=time.perf_counter_ns()
    with opener.open(req,timeout=180) as response:
        reply=json.load(response)
    wall=(time.perf_counter_ns()-start)/1e6
    if len(batch)==1:reply=[reply]
    found={r["id"]:r for r in reply}
    assert len(found)==len(batch)
    results=[]
    for item in batch:
        row=found[item["id"]]
        assert "error" not in row and not row["result"].get("isError"),(item,row)
        results.append(row["result"])
    return results,wall


def call(name,/,**args):
    return json.loads(request([(name,args)])[0][0]["content"][0]["text"])


def timelines():
    return {x["save_id"]:x for x in call("list_timelines")["timelines"]}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def copy_bandwidth():
    size=128*1024*1024
    src=bytearray(b"\xa5"*size)
    dst=bytearray(b"\x3c"*size)
    view=memoryview(dst)
    view[:]=src
    times=[]
    check=0
    for i in range(7):
        src[i*4096]=i
        start=time.perf_counter_ns()
        view[:]=src
        elapsed=(time.perf_counter_ns()-start)/1e9
        assert dst[i*4096]==i
        check^=dst[i*4096]
        times.append(elapsed)
    del view,src,dst
    median=statistics.median(times)
    return {"bytes_per_copy_payload":size,"copies":len(times),"elapsed_seconds":times,
            "payload_bytes_per_second":size/median,"read_plus_write_logical_bytes_per_second":2*size/median,
            "measurement":"one process, preallocated bytearray memoryview copy; CPU payload throughput, not GPU VRAM or measured DRAM traffic",
            "check":check}


def hardware():
    freq=[]
    if Path("/proc/cpuinfo").exists():
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("cpu MHz"):
                freq.append(float(line.split(":",1)[1]))
    nominal=os.environ.get("MINEIMATOR_PROFILE_NOMINAL_MHZ")
    info={"system":platform.platform(),"processor":platform.processor(),"logical_cpus":os.cpu_count(),
          "affinity_cpus":len(os.sched_getaffinity(0)) if hasattr(os,"sched_getaffinity") else None,
          "cpu_mhz_snapshot":freq,"nominal_mhz_if_reported":float(nominal) if nominal else None,
          "memory_copy":copy_bandwidth(),"frame_budgets_ms":{"60_hz":1000/60,"30_hz":1000/30}}
    f=float(nominal) if nominal else statistics.median(freq) if freq else None
    if f:info["one_core_cycle_budget_at_reported_mhz"]={"60_hz":f*1e6/60,"30_hz":f*1e6/30,
        "assumption":"reported nominal or sampled frequency held constant; not measured hardware cycles"}
    return info


def checkerboard(path):
    blocks=[]
    for x in range(16):
        for y in range(16):
            for z in range(16):
                if (x+y+z)%2==0:
                    blocks.append(compound(number("state",0),nlist("pos",3,[be("i",x),be("i",y),be("i",z)])))
    assert len(blocks)==2048
    data=root(number("DataVersion",3700),nlist("size",3,[be("i",16)]*3),
              nlist("palette",10,[compound(text("Name","minecraft:stone"))]),
              nlist("blocks",10,blocks),nlist("entities",10))
    path.write_bytes(gzip.compress(data,mtime=0))
    return path.read_bytes()


def wait_resource(filename):
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        matches=[r for r in resources if Path(r["filename"]).name==filename]
        if app["assets_ready"] and not app["window_state"] and len(matches)==1 and matches[0]["ready"]:
            return matches[0]
        time.sleep(.25)
    raise AssertionError(("scenery not ready",filename,app,resources))


def geometry_case(base,name,count,sparse,mixed):
    global serial
    directory=base/name
    directory.mkdir()
    call("project_action",action="new",name=name,folder=str(directory))
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#404040",
         sky_clouds_show=False,ground_show=False,fog_show=False,wind=True,wind_strength=2)
    ids=[]
    near=[]
    far=[]
    setup=time.perf_counter_ns()
    for i in range(0,count,16):
        calls=[]
        for j in range(i,min(i+16,count)):
            outside=sparse and j%2==1
            k=j//2 if sparse else j
            x=((k%16)-7.5)*22
            y=(k//16)*22
            if outside:x=10000 if k%2==0 else -10000
            calls.append(("create_object",{"type":"cube","name":f"cube {j}",
                 "values":{"POS_X":x,"POS_Y":y,"POS_Z":8}}))
        results,_=request(calls)
        for j,r in enumerate(results,i):
            sid=json.loads(r["content"][0]["text"])["save_id"]
            ids.append(sid)
            (far if sparse and j%2==1 else near).append(sid)
    assert len(ids)==count and len(set(ids))==count
    cube=near[0]
    call("add_keyframe",save_id=cube,frame=0,values={"POS_Z":8,"TRANSITION":"linear"})
    call("add_keyframe",save_id=cube,frame=10,values={"POS_Z":90,"TRANSITION":"linear"})
    extra=[]
    transparent=None
    crossing=None
    leaf_source=None
    leaf_bytes=None
    source=None
    source_bytes=None
    if mixed:
        source=base/"checkerboard.nbt"
        source_bytes=checkerboard(source)
        (out/"checkerboard.nbt").write_bytes(source_bytes)
        before=set(timelines())
        imported=call("import_asset_to_scene",path=str(source))
        assert imported["ok"],imported
        resource=wait_resource(source.name)
        loaded=timelines()
        roots=[sid for sid in set(loaded)-before if not loaded[sid].get("parent_save_id")]
        assert len(roots)==1,("checkerboard root",roots,imported,resource)
        scenery=roots[0]
        call("set_timeline_values",save_id=scenery,frame=0,values={
            "POS_X":-50,"POS_Y":-30,"POS_Z":0,"SCA_X":.15,"SCA_Y":.15,"SCA_Z":.15})
        before=set(timelines())
        call("duplicate_timeline",save_id=scenery)
        loaded=timelines()
        copies=[sid for sid in set(loaded)-before if not loaded[sid].get("parent_save_id")]
        assert len(copies)==1,("checkerboard duplicate",copies)
        clone=copies[0]
        call("set_timeline_values",save_id=clone,frame=0,values={"POS_X":50,"POS_Y":-30})
        extra.extend((scenery,clone))
        leaf_source=base/"wave-leaves.nbt"
        leaf_data=root(number("DataVersion",3700),nlist("size",3,[be("i",2)]*3),
              nlist("palette",10,[compound(text("Name","minecraft:oak_leaves"))]),
              nlist("blocks",10,[compound(number("state",0),nlist("pos",3,[be("i",i),be("i",0),be("i",0)])) for i in range(2)]),nlist("entities",10))
        leaf_bytes=gzip.compress(leaf_data,mtime=0)
        leaf_source.write_bytes(leaf_bytes)
        (out/leaf_source.name).write_bytes(leaf_bytes)
        before=set(timelines())
        assert call("import_asset_to_scene",path=str(leaf_source))["ok"]
        wait_resource(leaf_source.name)
        loaded=timelines()
        leaf_roots=[sid for sid in set(loaded)-before if not loaded[sid].get("parent_save_id")]
        assert len(leaf_roots)==1
        leaf=leaf_roots[0]
        call("set_timeline_values",save_id=leaf,frame=0,values={"POS_X":-75,"POS_Y":-105,"POS_Z":60})
        extra.append(leaf)
        for i in range(3):
            before=set(timelines())
            call("duplicate_timeline",save_id=leaf)
            loaded=timelines()
            copies=[sid for sid in set(loaded)-before if not loaded[sid].get("parent_save_id")]
            assert len(copies)==1
            call("set_timeline_values",save_id=copies[0],frame=0,values={"POS_X":-25+i*50,"POS_Y":-105,"POS_Z":60})
            extra.append(copies[0])
        before=set(timelines())
        char=call("create_object",type="character",name="bend control",values={"POS_X":0,"POS_Y":-30,"POS_Z":0})["save_id"]
        loaded=timelines()
        arms=[sid for sid in set(loaded)-before if sid!=char and "arm" in loaded[sid]["name"].lower()
              and call("configure_ik",save_id=sid)["bend_ik_supported"]]
        assert arms
        arm=arms[0]
        call("set_timeline_values",save_id=arm,frame=0,values={"BEND_ANGLE_X":0,"TRANSITION":"linear"})
        call("set_timeline_values",save_id=arm,frame=10,values={"BEND_ANGLE_X":45,"TRANSITION":"linear"})
        extra.extend((char,arm))
        crossing=far[0]
        initial_cross=10000
        call("add_keyframe",save_id=crossing,frame=0,values={"POS_X":initial_cross,"POS_Z":8,"TRANSITION":"linear"})
        call("add_keyframe",save_id=crossing,frame=10,values={"POS_X":-40,"POS_Y":-90,"POS_Z":65,"TRANSITION":"linear"})
        transparent=call("create_object",type="cube",name="alpha control",values={"POS_X":20,"POS_Y":-155,"POS_Z":65,"ALPHA":.5})["save_id"]
        call("set_timeline_values",save_id=transparent,frame=0,values={"POS_X":20,"POS_Y":-155,"POS_Z":65,"ALPHA":.5})
        call("set_timeline_values",save_id=transparent,frame=10,values={"POS_X":20,"POS_Y":-155,"POS_Z":65,"ALPHA":.5})
        translucent_far=call("create_object",type="cube",name="alpha far",values={"POS_X":-10000,"POS_Y":-155,"POS_Z":65,"ALPHA":.5})["save_id"]
        call("set_timeline_values",save_id=translucent_far,frame=0,values={"POS_X":-10000,"POS_Y":-155,"POS_Z":65,"ALPHA":.5})
        call("set_timeline_values",save_id=translucent_far,frame=10,values={"POS_X":-10000,"POS_Y":-155,"POS_Z":65,"ALPHA":.5})
        extra.extend((crossing,transparent,translucent_far))
    center=(len(near)-1)//16*11
    camera=call("create_object",type="camera",name="profile camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-450,220],target=[0,center,10])
    lights=[]
    for i,(x,y) in enumerate(((0,60),(-100,center),(100,center),(0,-65))):
        lights.append(call("create_object",type="point_light",name=f"light {i}",values={
            "POS_X":x,"POS_Y":y,"POS_Z":110,"LIGHT_RANGE":600,"LIGHT_STRENGTH":2,
            "LIGHT_COLOR":"#FFFFFF"})["save_id"])
    call("set_render_settings",shadows=True,samples=2)
    if mixed:call("select_timelines",save_ids=[])
    call("set_playback",marker=5,playing=False)
    saved=Path(call("project_action",action="save")["path"])
    before_bytes=saved.read_bytes()
    (out/f"{name}.miproject").write_bytes(before_bytes)
    shared_resource=None
    bend_marker=None
    cross_marker=None
    alpha_marker=None
    if mixed:
        doc=json.loads(before_bytes)
        by_id={t["id"]:t for t in doc["timelines"]}
        temp={t["id"]:t for t in doc["templates"]}
        first=temp[by_id[scenery]["temp"]]["scenery"]
        second=temp[by_id[clone]["temp"]]["scenery"]
        assert first==second,("duplicated scenery must share actual resource",first,second)
        shared_resource=first
        bend_marker=call("get_timeline",save_id=arm)["values"].get("BEND_ANGLE_X",0)
        assert 0<bend_marker<45,("native bend interpolation at marker 5",bend_marker)
        cross_marker=call("get_timeline",save_id=crossing)["values"].get("POS_X",0)
        alpha_marker=call("get_timeline",save_id=transparent)["values"].get("ALPHA",-1)
        assert 0<cross_marker<10000 and alpha_marker==.5,("native crossing/alpha control",cross_marker,alpha_marker)
    before=call("get_app_state")
    watched=list(dict.fromkeys([cube,near[-1],*far[:2],*extra,*lights,camera]))
    def states():
        return [json.loads(r["content"][0]["text"]) for r in request(
            [("get_timeline",{"save_id":sid}) for sid in watched])[0]]
    state_before=states()
    def assert_state():
        assert call("get_app_state")==before
        assert states()==state_before
        assert saved.read_bytes()==before_bytes
        if source:assert source.read_bytes()==source_bytes
        if leaf_source:assert leaf_source.read_bytes()==leaf_bytes
    setup_ms=(time.perf_counter_ns()-setup)/1e6
    samples=[]
    references={}
    def measure(renderer,frame,wind_mode,check_state):
        global serial
        args={"camera_save_id":camera,"renderer":renderer,"width":640,"height":360,
              "samples":2 if renderer=="realistic" else 1,"frame":frame}
        result,_=request([("render_camera_frame",args)])
        warm=base64.b64decode(result[0]["content"][1]["data"],validate=True)
        assert warm[:8]==b"\x89PNG\r\n\x1a\n"
        assert struct.unpack(">II",warm[16:24])==(640,360)
        references[renderer,frame,wind_mode]=digest(warm)
        (out/f"{name}-{renderer}-{frame}-{wind_mode}.png").write_bytes(warm)
        for group in range(2):
            if group==1:
                schedule=(("B",True),("A",False),("B",False),("B",False),("A",False))
            else:schedule=(("A",False),("B",False),("B",False),("A",False))
            for phase,warmup in schedule:
                serial+=1
                offset=(serial-1)%9
                assert phase==("B" if offset in (1,2,4,6,7) else "A")
                assert (group==0)==(offset<4) and warmup==(offset==4)
                result,wall=request([("render_camera_frame",dict(args,profile=True))])
                meta=json.loads(result[0]["content"][0]["text"])
                png=base64.b64decode(result[0]["content"][1]["data"],validate=True)
                assert png==warm,(name,renderer,frame,serial,digest(png),digest(warm))
                assert meta["frame"]==frame
                passes=meta["point_shadow_passes"]
                multi=meta["point_multiview_passes"]
                expected=4*args["samples"]
                assert (passes,multi) in ((expected*6,0),(expected,expected)),(meta,expected)
                samples.append({"serial":serial,"phase":phase,"group":group,"cold":group==0,"warmup":warmup,"renderer":renderer,
                                "frame":frame,"wind_mode":wind_mode,"png_sha256":digest(png),"wall_ms":wall,
                                "timing_ms":meta["timing_ms"],"render_pass_ms":meta["render_pass_ms"],
                                "point_shadow_passes":passes,"point_multiview_passes":multi})
            check_state()
        (out/f'{name}-profiles.json').write_text(json.dumps({'case':name,'samples':samples},indent=2),encoding='utf-8')
    for renderer in ("standard","realistic"):
        for frame in (0,10):
            measure(renderer,frame,"on",assert_state)
        assert references[renderer,0,"on"]!=references[renderer,10,"on"],"moving native scene must change image"
    assert_state()
    wind_changed={}
    alpha_changed={}
    cleanup=None
    if mixed:
        original_env=call("get_environment")
        assert original_env["wind"] and original_env["wind_strength"]>0
        call("set_environment",wind_strength=0)
        off_env=call("get_environment")
        assert off_env["wind_strength"]==0
        assert {k:v for k,v in off_env.items() if k!="wind_strength"}=={k:v for k,v in original_env.items() if k!="wind_strength"}
        off_state=call("get_app_state")
        off_rows=states()
        def assert_off():
            assert call("get_app_state")==off_state
            assert call("get_environment")==off_env
            assert states()==off_rows and saved.read_bytes()==before_bytes
            assert source.read_bytes()==source_bytes and leaf_source.read_bytes()==leaf_bytes
        for renderer in ("standard","realistic"):
            measure(renderer,10,"off",assert_off)
            wind_changed[renderer]=references[renderer,10,"on"]!=references[renderer,10,"off"]
        call("set_environment",wind_strength=original_env["wind_strength"])
        assert call("get_environment")==original_env
        assert states()==state_before and saved.read_bytes()==before_bytes
        for renderer in ("standard","realistic"):
            args={"camera_save_id":camera,"renderer":renderer,"width":640,"height":360,
                  "samples":2 if renderer=="realistic" else 1,"frame":10}
            result,_=request([("render_camera_frame",args)])
            assert digest(base64.b64decode(result[0]["content"][1]["data"],validate=True))==references[renderer,10,"on"]
        alpha_evidence=[]
        def snapshot(label):
            row={"label":label,"app":call("get_app_state"),"states":states(),"disk_sha":digest(saved.read_bytes())}
            alpha_evidence.append(row)
            (out/"alpha-control-state.json").write_text(json.dumps(alpha_evidence,indent=2),encoding="utf-8")
            return row
        assert snapshot("before")["states"]==state_before
        call("set_timeline_values",save_id=transparent,frame=10,values={"ALPHA":1})
        assert snapshot("edited")["app"]["timeline_marker"]==10
        for renderer in ("standard","realistic"):
            args={"camera_save_id":camera,"renderer":renderer,"width":640,"height":360,
                  "samples":2 if renderer=="realistic" else 1,"frame":10}
            result,_=request([("render_camera_frame",args)])
            img=base64.b64decode(result[0]["content"][1]["data"],validate=True)
            (out/f"{name}-{renderer}-10-alpha-solid.png").write_bytes(img)
            alpha_changed[renderer]=digest(img)!=references[renderer,10,"on"]
        assert call("history_action",action="undo")["ok"]
        snapshot("undo")
        assert call("history_action",action="redo")["ok"]
        snapshot("redo")
        assert call("history_action",action="undo")["ok"]
        call("select_timelines",save_ids=before["selected_save_ids"])
        call("set_playback",marker=before["timeline_marker"],playing=before["timeline_playing"])
        assert snapshot("restored")["states"]==state_before and saved.read_bytes()==before_bytes
        assert all(alpha_changed.values()),("native alpha positive control",alpha_changed)
        for renderer in ("standard","realistic"):
            args={"camera_save_id":camera,"renderer":renderer,"width":640,"height":360,
                  "samples":2 if renderer=="realistic" else 1,"frame":10}
            result,_=request([("render_camera_frame",args)])
            assert digest(base64.b64decode(result[0]["content"][1]["data"],validate=True))==references[renderer,10,"on"]
        assert serial==90
        serial+=1
        args={"camera_save_id":camera,"renderer":"standard","width":640,"height":360,"samples":1,"frame":10,"profile":True}
        result,wall=request([("render_camera_frame",args)])
        meta=json.loads(result[0]["content"][0]["text"])
        img=base64.b64decode(result[0]["content"][1]["data"],validate=True)
        assert digest(img)==references["standard",10,"on"]
        assert states()==state_before and saved.read_bytes()==before_bytes
        cleanup={"serial":serial,"renderer":"standard","frame":10,"wind_mode":"on","png_sha256":digest(img),
                 "wall_ms":wall,"timing_ms":meta["timing_ms"],"render_pass_ms":meta["render_pass_ms"]}
    end=Path(call("project_action",action="save")["path"]).read_bytes()
    assert json.loads(end)==json.loads(before_bytes)
    assert states()==state_before and call('get_app_state')==before
    assert all(wind_changed.values()),("native positive wind control",wind_changed)
    return {"name":name,"objects":count,"near":len(near),"far":len(far),"point_lights":len(lights),
            "checkerboard_isolated_blocks":2048 if mixed else 0,"checkerboard_copies":2 if mixed else 0,
            "native_bend_control":mixed,"native_bend_marker":bend_marker,"shared_scenery_resource":shared_resource,
            "checkerboard_sha256":digest(source_bytes) if source_bytes is not None else None,
            "setup_ms":setup_ms,"source_exact":True,
            "project_state_exact":True,"wind_changed":wind_changed,"alpha_changed":alpha_changed,"cross_marker":cross_marker,"alpha_marker":alpha_marker,"cleanup":cleanup,"leaf_source_sha256":digest(leaf_bytes) if leaf_source else None,"samples":samples}


assert call("get_app_state")["assets_ready"]
report={"revision":opts.revision,"graphics":opts.graphics,"hardware":hardware(),"cases":[]}
base=opts.project_root
base.mkdir()
for opts_case in (("sparse512",512,True,False),("mixed128",128,True,True)):
    case=geometry_case(base,*opts_case)
    report["cases"].append(case)
    (out/"shadow-compact.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("native shadow compact case",case["name"],"exact images and state",len(case["samples"]),flush=True)
print("native shadow compact exact paired scene oracle passed",flush=True)
