import argparse
import copy
import hashlib
import json
from pathlib import Path
import shutil
import statistics
import struct
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("mode", choices=("seed","run","compare"))
parser.add_argument("--port", type=int, default=47430)
parser.add_argument("--fixture", type=Path, required=True)
parser.add_argument("--out", type=Path, required=True)
parser.add_argument("--round", default="")
args = parser.parse_args()
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
url = f"http://127.0.0.1:{args.port}"
rid = 0


def rpc(name, /, **parameters):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":parameters}}).encode()
    req = urllib.request.Request(url+"/mcp", body,
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req, timeout=120) as response:
        message = json.load(response)
    assert "error" not in message, message
    result = message["result"]
    assert not result.get("isError",False), (name,result)
    return result


def call(name, /, **parameters):
    return json.loads(rpc(name, **parameters)["content"][0]["text"])


def ready():
    deadline = time.monotonic()+240
    while time.monotonic()<deadline:
        try:
            with opener.open(url+"/health",timeout=2) as response:
                state=json.load(response)
            if state.get("ok") is True and state.get("assets_ready") is True and state.get("window_state")=="":
                return
        except (OSError, ValueError):
            pass
        time.sleep(.1)
    raise RuntimeError("native scene readiness timed out")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def canonical(root):
    return json.dumps(root, sort_keys=True, separators=(",",":"), ensure_ascii=False).encode()


def check_ordinary(root):
    assert root["format"] == 38 and "animation_layers" not in root
    assert "CHANNEL_CURVES" not in json.dumps(root, ensure_ascii=False)
    cubes = [t for t in root["timelines"] if t["id"].startswith("ordinary-cube-")]
    assert len(cubes) == 1024 and sum(len(t["keyframes"]) for t in cubes)==6144
    assert len({t["id"] for t in root["timelines"]})==len(root["timelines"])


def seed():
    ready()
    args.out.mkdir(parents=True,exist_ok=False)
    call("project_action",action="new",name="ordinary-seed",folder=str(args.out.resolve()))
    cube=call("create_object",type="cube",name="ordinary seed cube")["save_id"]
    camera=call("create_object",type="camera",name="ordinary camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-780,620],target=[0,300,50])
    for frame in range(0,60,10):
        call("add_keyframe",save_id=cube,frame=frame,
            values={"POS_X":0,"POS_Y":0,"POS_Z":8+frame,"ROT_X":frame,
                "ROT_Y":frame/2,"ROT_Z":frame/4,"SCA_X":1.0+frame/100,
                "SCA_Y":1.0+frame/200,"SCA_Z":1.0+frame/300})
    raw=Path(call("project_action",action="save")["path"]).read_bytes()
    root=json.loads(raw)
    assert root["format"]==38
    source=next(t for t in root["timelines"] if t["id"]==cube)
    assert len(source["keyframes"])==6
    root["timelines"]=[t for t in root["timelines"] if t["id"]!=cube]
    next(t for t in root["timelines"] if t["id"]==camera)["name"]="ordinary camera"
    start_index=max((t.get("parent_tree_index",-1) for t in root["timelines"]),default=-1)+1
    for i in range(1024):
        t=copy.deepcopy(source)
        t["id"]=f"ordinary-cube-{i:04d}"
        t["name"]=f"ordinary cube {i:04d}"
        t["parent_tree_index"]=start_index+i
        for frame, values in t["keyframes"].items():
            f=int(frame)
            values["POS_X"]=(i%32-15.5)*22
            values["POS_Y"]=(i//32)*22
            values["POS_Z"]=8+f+(i%5)*3
            values["ROT_X"]=f+(i%7)*5
            values["ROT_Y"]=f/2+(i%3)*8
            values["ROT_Z"]=f/4
        root["timelines"].append(t)
    root["project"]["name"]="scene"
    check_ordinary(root)
    args.fixture.parent.mkdir(parents=True,exist_ok=True)
    assert not args.fixture.exists()
    args.fixture.write_bytes(canonical(root))
    print(json.dumps({"fixture_sha":sha(args.fixture.read_bytes()),"timelines":len(root["timelines"]),
        "cubes":1024,"cube_keyframes":6144,"camera":camera}))


def run():
    ready()
    args.out.mkdir(parents=True,exist_ok=False)
    source=args.fixture.read_bytes()
    root=json.loads(source)
    check_ordinary(root)
    camera=next(t["id"] for t in root["timelines"] if t["type"]=="camera" and t.get("name")=="ordinary camera")
    results=[]
    markers=[.5,5.25,9.5,10.25,15.5,19.5,20.5,25.25,30.5,35.25,40.5,49.5]
    for trial in range(4):
        folder=args.out/f"trial-{trial}"
        folder.mkdir()
        scene=folder/"scene.miproject"
        scene.write_bytes(source)
        t=time.perf_counter()
        call("project_action",action="open",path=str(scene.resolve()))
        ready()
        load=(time.perf_counter()-t)*1000
        wall=[]
        for marker in markers:
            t=time.perf_counter()
            call("set_playback",marker=marker,playing=False)
            wall.append((time.perf_counter()-t)*1000)
        samples={}
        for id in ("ordinary-cube-0000","ordinary-cube-0512","ordinary-cube-1023"):
            samples[id]=call("get_timeline",save_id=id)["values"]
        t=time.perf_counter()
        saved=Path(call("project_action",action="save")["path"])
        ready()
        save=(time.perf_counter()-t)*1000
        saved_bytes=saved.read_bytes()
        actual=json.loads(saved_bytes)
        check_ordinary(actual)
        png=folder/"preview.png"
        rpc("render_camera_frame",camera_save_id=camera,frame=25.25,width=128,height=128,
            renderer="quick",save_path=str(png.resolve()))
        pixels=png.read_bytes()
        assert pixels.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II",pixels[16:24])==(128,128)
        assert len(pixels)>1024
        assert sha(args.fixture.read_bytes())==sha(source)
        result={"trial":trial,"load_ms":load,"save_ms":save,"seek_ms":wall,
            "semantic_sha":sha(canonical(actual)),"png_sha":sha(pixels),"samples_sha":sha(canonical(samples)),"saved_bytes_sha":sha(saved_bytes)}
        results.append(result)
        print(json.dumps(result),flush=True)
    report={"round":args.round,"fixture_sha":sha(source),"trials":results[1:],"warmup":results[0]}
    (args.out/"report.json").write_text(json.dumps(report,indent=2))


def compare():
    rounds=[json.loads((args.out/name/"report.json").read_text()) for name in ("a1","b1","b2","a2")]
    assert [r["round"] for r in rounds]==["a1","b1","b2","a2"]
    assert len({r["fixture_sha"] for r in rounds})==1
    trials=[t for r in rounds for t in r["trials"]]
    assert len(trials)==12 and all(len(t["seek_ms"])==12 for t in trials)
    all_trials=trials+[r["warmup"] for r in rounds]
    for key in ("semantic_sha","png_sha","samples_sha","saved_bytes_sha"):
        assert len({t[key] for t in all_trials})==1,(key,[t[key] for t in all_trials])
    def median(group,key):
        if key=="seek_ms":
            return statistics.median(x for r in group for t in r["trials"] for x in t[key])
        return statistics.median(t[key] for r in group for t in r["trials"])
    before=[rounds[0],rounds[3]]
    after=[rounds[1],rounds[2]]
    results={key:{"baseline_median":median(before,key),"candidate_median":median(after,key),
        "ratio":median(after,key)/median(before,key)} for key in ("load_ms","save_ms","seek_ms")}
    print(json.dumps(results,indent=2))
    assert all(r["ratio"]<=1.10 for r in results.values()),("ordinary regression >10%",results)


{"seed":seed,"run":run,"compare":compare}[args.mode]()
