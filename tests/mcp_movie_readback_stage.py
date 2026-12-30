import argparse
import hashlib
import json
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
args=parser.parse_args()
url=f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid=0
ffmpeg=shutil.which("ffmpeg")
ffprobe=shutil.which("ffprobe")
assert ffmpeg and ffprobe

def call(name,/,**arguments):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                     "params":{"name":name,"arguments":arguments}}).encode()
    req=urllib.request.Request(url,data,{"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=120) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,arguments,result)
    return json.loads(result["content"][0]["text"])

def idle():
    end=time.monotonic()+120
    while time.monotonic()<end:
        if call("render_queue_status")["editor_idle"]: return
        time.sleep(.1)
    raise AssertionError("editor not ready")

def export(path,camera,width,height,renderer,legacy,frames=12,inject=False,cancel=False):
    begin=time.perf_counter_ns()
    request=call("export_video",output_path=str(path),width=width,height=height,fps=24,renderer=renderer,
                 camera_save_id=camera,start_frame=0,end_frame=frames,include_audio=False,
                 native_readback_legacy=legacy,native_readback_inject=inject)
    job=request["job_id"]
    deadline=time.monotonic()+240
    cancelled=False
    while time.monotonic()<deadline:
        status=call("get_export_status",job_id=job,native_readback_probe=True)
        if status["state"] not in ("starting","running"):
            break
        if cancel and not cancelled and status["frames_done"]>0:
            assert call("cancel_export",job_id=job)["cancel_requested"]
            cancelled=True
        time.sleep(.1)
    else:
        raise AssertionError("native movie export timeout")
    wall=(time.perf_counter_ns()-begin)/1e6
    metrics=status["native_readback"]
    count=status["frames_done"]
    assert metrics["frames"]==count and count>0,(status,metrics)
    if metrics["d3d"]:
        assert metrics["allocations"]==metrics["releases"],metrics
        assert metrics["allocations"]+metrics["reuses"]==count,metrics
        if legacy:
            assert metrics["allocations"]==count and metrics["reuses"]==0,metrics
        else:
            expected=2 if inject else 1
            assert metrics["allocations"]==expected and metrics["reuses"]==count-expected,metrics
        assert metrics["failures"]==int(inject),metrics
        assert metrics["black_frames"]==int(inject),metrics
    else:
        assert metrics["allocations"]==metrics["reuses"]==metrics["releases"]==metrics["failures"]==0,metrics
        assert metrics["black_frames"]==0,metrics
    if cancel:
        assert cancelled and status["state"]=="cancelled" and count<status["total_frames"],status
        return metrics
    assert status["state"]=="succeeded" and count==status["total_frames"]==request["total_frames"],status
    assert path.is_file() and path.stat().st_size>0
    streams=json.loads(subprocess.check_output([ffprobe,"-v","error","-count_frames","-show_entries",
        "stream=codec_type,start_time,duration,width,height,nb_read_frames","-of","json",str(path)]))["streams"]
    assert len(streams)==1 and streams[0]["codec_type"]=="video",streams
    video=streams[0]
    assert (video["width"],video["height"],int(video["nb_read_frames"]))==(width,height,count),video
    assert abs(float(video["duration"])-count/24)<=1/24+1e-6,video
    packets=json.loads(subprocess.check_output([ffprobe,"-v","error","-show_packets","-show_data_hash","sha256",
        "-show_entries","packet=stream_index,pts,dts,duration,size,data_hash","-of","json",str(path)]))["packets"]
    assert len(packets)==count and all("data_hash" in p for p in packets),packets[:4]
    decoded=subprocess.check_output([ffmpeg,"-v","error","-i",str(path),"-map","0:v:0","-f","framemd5","-"])
    lines=[line for line in decoded.splitlines() if line and not line.startswith(b"#")]
    assert len(lines)==count and len({line.split(b",")[-1].strip() for line in lines})>=3,lines[:5]
    proof=(metrics["rgba_sha256"],hashlib.sha256(decoded).hexdigest(),packets,streams)
    row=(metrics["readback_ms"],wall,metrics["allocations"],metrics["reuses"],metrics["releases"],metrics["black_frames"])
    return proof,row,metrics["d3d"]

with tempfile.TemporaryDirectory(prefix="native-movie-readback-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="movie readback",folder=str(root/"project"))
    camera=call("create_object",type="camera",name="readback camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-160,60],target=[0,0,10])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    cube=call("create_object",type="cube",name="moving cube")["save_id"]
    for frame,x,z,rot,color in ((0,-25,0,0,0xe05030),(24,25,25,90,0x3050e0)):
        call("add_keyframe",save_id=cube,frame=frame,values={"POS_X":x,"POS_Z":z,"ROT_Y":rot,
             "RGB_MUL":color,"SCA_X":3,"SCA_Y":2,"SCA_Z":1.5,"TRANSITION":"linear"})
    small=call("create_object",type="cube",name="orientation cue",values={"POS_X":-25,"POS_Z":25,
         "SCA_X":.5,"SCA_Y":.5,"SCA_Z":.5,"RGB_MUL":0x33dd55})["save_id"]
    call("set_playback",marker=3,tempo=24,playing=False)
    path=Path(call("project_action",action="save")["path"])
    source=path.read_bytes()
    before=call("get_app_state")
    def state():
        idle()
        actual=call("get_app_state")
        for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height","timeline_marker","project_tempo"):
            assert actual[key]==before[key],(key,actual[key],before[key])
        assert path.read_bytes()==source
    cancelled=export(root/"cancel.mp4",camera,960,540,"quick",False,frames=240,cancel=True)
    state()
    d3d=cancelled["d3d"]
    order=(True,False,False,True,False,True,True,False)
    for width,height,renderer in ((960,540,"quick"),(1920,1080,"quick"),(1920,1080,"standard")):
        expected=None
        rows=[]
        trials=(True,False)+order if d3d else (True,False)
        for trial,legacy in enumerate(trials):
            proof,row,backend=export(root/f"readback-{width}-{renderer}-{trial}.mp4",camera,width,height,renderer,legacy)
            assert backend==d3d
            if expected is None: expected=proof
            assert proof==expected,(width,height,renderer,trial,proof[:2],expected[:2])
            state()
            if trial>=2:
                rows.append((legacy,*row))
                print("native movie readback trial",width,height,renderer,"legacy" if legacy else "direct",*row,flush=True)
        if d3d:
            for legacy in (True,False):
                selected=[r for r in rows if r[0]==legacy]
                print("native movie readback median",width,height,renderer,"legacy" if legacy else "direct",
                      *[statistics.median(r[i] for r in selected) for i in range(1,7)],flush=True)
    if d3d:
        expected=None
        for legacy in (True,False):
            proof,row,backend=export(root/f"readback-injected-{legacy}.mp4",camera,960,540,"quick",legacy,frames=8,inject=True)
            assert backend
            if expected is None: expected=proof
            assert proof==expected,(proof[:2],expected[:2])
            state()
        print("native movie readback injected map failure released staging, exact black frame and recovered subsequent frames",flush=True)
    print("native movie readback: exact 960x540 and 1080p raw RGBA, encoded packets, decoded video, cancel and size retry passed",flush=True)
