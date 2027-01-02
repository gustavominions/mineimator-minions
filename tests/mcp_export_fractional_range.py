import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import time
import urllib.request

parser = argparse.ArgumentParser(description="native half-open fractional export timing regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=False)
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
width, height = 192, 128


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}},allow_nan=False).encode(),
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request,timeout=180) as response:
        reply=json.load(response)
    assert reply.get("id")==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def terminal(job):
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        state=call("get_export_status",job_id=job)
        if state["state"] not in ("starting","running"):
            assert state["state"]=="succeeded",state
            return state
        time.sleep(.05)
    raise AssertionError("native export did not complete")


def idle():
    deadline=time.monotonic()+30
    while time.monotonic()<deadline:
        queue=call("render_queue_status")
        if queue["editor_idle"]:
            return queue
        time.sleep(.05)
    raise AssertionError("native editor did not become idle")


def png(data):
    assert data.startswith(b"\x89PNG\r\n\x1a\n") and data.endswith(bytes.fromhex("0000000049454e44ae426082"))
    assert struct.unpack(">II",data[16:24])==(width,height)
    return data


def preview(frame,mode,samples):
    args=dict(camera_save_id=camera,frame=frame,width=width,height=height,
              renderer=mode,remove_background=True)
    if mode=="realistic":
        args["samples"]=samples
    response=call("render_camera_frame",raw=True,**args)
    meta=json.loads(response["content"][0]["text"])
    assert meta["camera_save_id"]==camera and meta["frame"]==frame and meta["samples"]==samples,meta
    return png(base64.b64decode(response["content"][1]["data"],validate=True))


def snapshot(project):
    app=call("get_app_state")
    app.pop("export")
    queue=app.pop("render_queue")
    assert not queue["jobs"] and queue["editor_idle"],queue
    assert app["timeline_marker"]==7 and not app["project_changed"] and app["selected_save_ids"]==[subject],app
    return app,call("list_timelines"),call("get_timelines",save_ids=[camera,subject],include_keyframes=True),project.read_bytes()


assert call("get_app_state")["assets_ready"]
assert not idle()["jobs"]
call("project_action",action="new",name="fractional export",folder=str(root/"scene"))
camera=call("create_object",type="camera",name="fractional camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,frame=0,pos=[0,-120,12],target=[0,0,12])
subject=call("create_object",type="cube",name="moving marker",
             values={"POS_X":-25,"POS_Y":0,"POS_Z":12,"RGB_MUL":"#F04020"})["save_id"]
call("set_rotation_pivot",save_id=subject,position=[0,0,0],enabled=True)
for frame,x in enumerate((-25,25,-20,20,-15,15,-10,10,0)):
    call("set_timeline_values",save_id=subject,frame=frame,values={"POS_X":x,"TRANSITION":"linear"})
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#808080",sky_color="#101010")
call("select_timelines",save_ids=[subject])

cases=(
    ("decimal-endpoint",30,100,.1,.4,[.1]),
    ("decimal-two-frames",30,100,.1,math.nextafter(.4,math.inf),[.1,.4]),
    ("equal-rate",25,25,0.0,7.0,list(range(7))),
    ("nextafter-below",25,25,0.0,math.nextafter(7.0,0.0),list(range(7))),
    ("nextafter-above",25,25,0.0,math.nextafter(7.0,math.inf),list(range(8))),
    ("fractional-grid",24,60,1.125,3.1,[1.125,1.525,1.925,2.325,2.725]),
)
failures=[]
for label,tempo,fps,start,end,markers in cases:
    call("set_playback",marker=7,tempo=tempo,playing=False)
    call("select_timelines",save_ids=[subject])
    saved=call("project_action",action="save")
    assert saved["saved"] and idle()["editor_idle"]
    project=Path(saved["path"])
    original=snapshot(project)
    assert original[0]["project_tempo"]==tempo
    count=len(markers)
    assert all(start<=frame<end for frame in markers)
    assert start+count*tempo/fps>=end
    mode,samples=("realistic",2) if label=="decimal-two-frames" else ("quick",1)
    refs=[preview(frame,mode,samples) for frame in markers]
    assert len(set(refs))==count
    endpoint=preview(end,mode,samples)
    if label=="decimal-endpoint":
        assert endpoint!=refs[-1]
    assert snapshot(project)==original
    context=call("get_shot_context",camera_save_id=camera,start_frame=start,end_frame=end,fps=fps)
    interval=context["video_range"]
    assert interval["start_frame"]==start and interval["end_frame"]==end and interval["fps"]==fps,interval
    preflight=call("render_preflight",camera_save_id=camera,start_frame=start,end_frame=end,
                   output_path=str(root/(label+"-sequence")))
    assert preflight["ready"] and preflight["start_frame"]==start and preflight["end_frame"]==end,preflight

    queued_path=root/(label+"-queued.mp4")
    queued=call("render_queue_add",jobs=[{"camera_save_id":camera,"output_path":str(queued_path),
                "start_frame":start,"end_frame":end,"fps":fps,"width":width,"height":height,
                "renderer":mode,"include_audio":False}])
    assert len(queued["jobs"])==1
    job=queued["jobs"][0]
    assert job["state"]=="pending" and job["frames_done"]==0 and job["options"]["start_frame"]==start
    assert job["options"]["end_frame"]==end and job["options"]["fps"]==fps
    assert call("render_queue_control",action="remove",job_ids=[job["job_id"]])["jobs"]==[]
    assert not queued_path.exists() and snapshot(project)==original

    path=root/(label+"-sequence")
    args=dict(camera_save_id=camera,start_frame=start,end_frame=end,fps=fps,width=width,height=height,
              renderer=mode,remove_background=True)
    if mode=="realistic":
        args["samples"]=samples
    begun=call("export_image_sequence",output_directory=str(path),**args)
    finished=terminal(begun["job_id"])
    assert idle()["editor_idle"]
    observed=begun["total_frames"]
    assert finished["frames_done"]==finished["total_frames"]==observed
    assert finished["plan"]["start_frame"]==start and finished["plan"]["end_frame"]==end
    assert finished["plan"]["fps"]==fps and finished["plan"]["project_tempo"]==tempo
    assert interval["output_frames"]==job["total_frames"]==observed
    digits=len(str(observed))
    names=[f"frame_{i+1:0{digits}d}.png" for i in range(observed)]
    assert sorted(p.name for p in path.iterdir())==names
    actual=[png((path/name).read_bytes()) for name in names]
    prefix=actual[:min(count,observed)]
    assert prefix==refs[:len(prefix)],(label, [hashlib.sha256(p).hexdigest() for p in prefix],
                                       [hashlib.sha256(p).hexdigest() for p in refs[:len(prefix)]])
    if observed!=count:
        failures.append({"case":label,"expected":count,"actual":observed})
        if label=="decimal-endpoint" and observed==2:
            assert actual[1]==endpoint,"extra frame does not match exclusive endpoint"
    print("native fractional export "+json.dumps({"case":label,"markers":markers,"end":end,"expected":count,
          "context":interval["output_frames"],"queue":job["total_frames"],"start":observed,
          "finish":finished["frames_done"],"exact_prefix":True,
          "last_is_end":actual[-1]==endpoint,"sha256":[hashlib.sha256(p).hexdigest() for p in actual]}),flush=True)
    resumed=root/(label+"-resumed")
    resumed.mkdir()
    kept=(resumed/names[0])
    kept.write_bytes(actual[0])
    retry=terminal(call("export_image_sequence",output_directory=str(resumed),resume_existing=True,**args)["job_id"])
    assert idle()["editor_idle"]
    assert retry["skipped_frames"]==1 and retry["frames_done"]==retry["total_frames"]==observed
    assert sorted(p.name for p in resumed.iterdir())==names
    assert [png((resumed/name).read_bytes()) for name in names]==actual
    assert snapshot(project)==original
    print("native fractional resume exact "+label,flush=True)
assert not failures,failures
print("native half-open fractional schedule context queue preview sequence and resume exact",flush=True)
