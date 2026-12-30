import argparse
import base64
import hashlib
import json
from pathlib import Path
import statistics
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
args = parser.parse_args()
url = f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid = 0

def call(name, /, *, raw=False, **arguments):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                       "params":{"name":name,"arguments":arguments}}).encode()
    req = urllib.request.Request(url, data, {"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req, timeout=90) as response:
        reply = json.load(response)
    result = reply["result"]
    assert not result.get("isError"), (name,arguments,result)
    return result if raw else json.loads(result["content"][0]["text"])

def idle():
    limit = time.monotonic() + 60
    while time.monotonic() < limit:
        if call("render_queue_status")["editor_idle"]:
            return
        time.sleep(.05)
    raise AssertionError("render fixture editor not idle")

with tempfile.TemporaryDirectory(prefix="native-gl-uniform-") as tmp:
    root = Path(tmp)
    call("project_action",action="new",name="gl-uniforms",folder=str(root/"project"))
    camera = call("create_object",type="camera",name="uniform camera")["save_id"]
    cubes = []
    for z in range(8):
        for x in range(9):
            color = ("#A73578","#4CA84A","#DA9E35")[(x//3+z//2)%3]
            cube = call("create_object",type="cube",name=f"cube {x} {z}",
                        values={"POS_X":(x-4)*22,"POS_Y":0,"POS_Z":z*22+8,
                                "SCA_X":1.1,"SCA_Y":1.1,"SCA_Z":1.1,"RGB_MUL":color})["save_id"]
            cubes.append(cube)
    call("camera_look_at",save_id=camera,pos=[0,-350,90],target=[0,0,85])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    call("set_playback",marker=7,tempo=30,playing=False)
    project = Path(call("project_action",action="save")["path"])
    source = project.read_bytes()
    idle()
    before = call("get_app_state")
    order=(True,False,False,True,False,True,True,False)
    total_skipped=0
    for renderer,samples in (("quick",None),("standard",None),("realistic",2)):
        options=dict(camera_save_id=camera,renderer=renderer,width=960,height=540,frame=2,
                     profile=True,remove_background=True)
        if samples is not None:
            options["samples"]=samples
        rows=[]
        expected=None
        counts=None
        for idx,legacy in enumerate((True,False)+order):
            t=time.perf_counter_ns()
            reply=call("render_camera_frame",raw=True,native_uniform_legacy=legacy,**options)
            wall=(time.perf_counter_ns()-t)/1e6
            meta=json.loads(reply["content"][0]["text"])
            png=base64.b64decode(reply["content"][1]["data"],validate=True)
            assert meta["width"]==960 and meta["height"]==540 and meta["samples"]==(samples or 1)
            assert meta["bytes"]==len(png)
            if expected is None:
                expected=png
                counts=meta["native_scalar_attempts"]
                assert counts>0
            assert png==expected, (renderer,idx,hashlib.sha256(expected).hexdigest(),hashlib.sha256(png).hexdigest())
            attempts,issued,skipped=(meta[k] for k in ("native_scalar_attempts","native_scalar_issued","native_scalar_skipped"))
            assert attempts==counts and attempts==issued+skipped
            if legacy:
                assert skipped==0
            else:
                total_skipped+=skipped
            if idx>=2:
                row=(legacy,meta["timing_ms"]["render"],meta["timing_ms"]["total"],wall,issued,skipped)
                rows.append(row)
                print("native GL scalar trial",renderer,idx-2,"legacy" if legacy else "direct",
                      f"render_ms {row[1]:.6f} total_ms {row[2]:.6f} wall_ms {wall:.6f} issued {issued} skipped {skipped}",flush=True)
        assert [r[0] for r in rows]==list(order)
        for legacy in (True,False):
            selected=[r for r in rows if r[0]==legacy]
            print("native GL scalar median",renderer,"legacy" if legacy else "direct",
                  *[f"{statistics.median(r[i] for r in selected):.6f}" for i in (1,2,3,4,5)],flush=True)
        idle()
        state=call("get_app_state")
        for k in ("active_camera_save_id","project_changed","project_video_width","project_video_height",
                  "timeline_marker","project_tempo","project_render_samples"):
            assert state[k]==before[k],(k,state[k],before[k])
        assert project.read_bytes()==source
    assert total_skipped>0
print("native GL scalar uniform cache: exact quick standard realistic PNGs and native setter counts passed",flush=True)
