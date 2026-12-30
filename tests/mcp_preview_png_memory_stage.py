import argparse
import base64
import hashlib
import json
from pathlib import Path
import statistics
import struct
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
    assert not result.get("isError"), (name, arguments, result)
    return result if raw else json.loads(result["content"][0]["text"])

def idle():
    limit = time.monotonic() + 60
    while time.monotonic() < limit:
        if call("render_queue_status")["editor_idle"]:
            return
        time.sleep(.05)
    raise AssertionError("preview fixture editor not idle")

with tempfile.TemporaryDirectory(prefix="native-preview-png-") as root:
    root = Path(root)
    call("project_action", action="new", name="preview-png", folder=str(root/"project"))
    camera = call("create_object", type="camera", name="preview camera")["save_id"]
    cube = call("create_object", type="cube", name="preview cube",
                values={"SCA_X":5,"SCA_Y":5,"SCA_Z":5,"RGB_MUL":"#B53173"})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-180,50],target=[0,0,20])
    call("set_environment", sky_clouds_show=False, ground_show=False)
    call("set_playback", marker=7, tempo=30, playing=False)
    project = Path(call("project_action",action="save")["path"])
    source = project.read_bytes()
    idle()
    before = call("get_app_state")
    order = (True,False,False,True,False,True,True,False)
    expected = {}
    for renderer, alpha, samples in (("quick",False,None),("quick",True,None),
                                      ("standard",False,None),("standard",True,None),
                                      ("realistic",True,2)):
        key = (renderer, alpha, samples)
        opts = dict(camera_save_id=camera,renderer=renderer,width=960,height=540,frame=2,
                    remove_background=alpha,profile=True)
        if samples is not None:
            opts["samples"] = samples
        rows = []
        for index, legacy in enumerate((True,False)+order):
            t = time.perf_counter_ns()
            result = call("render_camera_frame", raw=True, native_preview_png_legacy=legacy,**opts)
            wall = (time.perf_counter_ns()-t)/1e6
            meta = json.loads(result["content"][0]["text"])
            data = base64.b64decode(result["content"][1]["data"],validate=True)
            assert data.startswith(b"\x89PNG\r\n\x1a\n") and data.endswith(bytes.fromhex("0000000049454e44ae426082"))
            assert struct.unpack(">II",data[16:24]) == (960,540)
            assert meta["bytes"] == len(data) and meta["samples"] == (samples or 1)
            if index == 0:
                expected[key] = data
            assert data == expected[key], (key,index,hashlib.sha256(expected[key]).hexdigest(),hashlib.sha256(data).hexdigest())
            timing = meta["timing_ms"]
            assert all(k in timing for k in ("readback_encode","read_png","total","restore"))
            if index >= 2:
                rows.append((legacy,timing["readback_encode"]+timing["read_png"],timing["total"],wall))
                print("native preview PNG trial",renderer,int(alpha),index-2,"legacy" if legacy else "direct",
                      f"encode_read_ms {rows[-1][1]:.6f} total_ms {rows[-1][2]:.6f} wall_ms {wall:.6f}",flush=True)
        assert [r[0] for r in rows] == list(order)
        for legacy in (True,False):
            selected = [r for r in rows if r[0] == legacy]
            print("native preview PNG median",renderer,int(alpha),"legacy" if legacy else "direct",
                  *[f"{statistics.median(r[i] for r in selected):.6f}" for i in (1,2,3)],flush=True)
        for legacy in (True,False):
            path = root / f"saved-{renderer}-{int(alpha)}-{int(legacy)}.png"
            result = call("render_camera_frame", raw=True, native_preview_png_legacy=legacy,
                          save_path=str(path),**opts)
            meta = json.loads(result["content"][0]["text"])
            png = base64.b64decode(result["content"][1]["data"],validate=True)
            assert path.read_bytes() == png == expected[key] and Path(meta["saved_path"]) == path
        idle()
        state = call("get_app_state")
        for k in ("active_camera_save_id","project_changed","project_video_width","project_video_height",
                  "timeline_marker","project_tempo","project_render_samples"):
            assert state[k] == before[k], (k,state[k],before[k])
        assert project.read_bytes() == source
    assert expected[("quick",False,None)] != expected[("quick",True,None)]
    assert expected[("standard",False,None)] != expected[("standard",True,None)]
print("native preview PNG memory: exact quick standard realistic alpha previews and saved files, native timings and restoration passed",flush=True)
