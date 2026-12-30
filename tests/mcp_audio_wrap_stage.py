import argparse
import copy
import hashlib
import json
from pathlib import Path
import random
import shutil
import statistics
import struct
import subprocess
import tempfile
import time
import urllib.request
import uuid
import wave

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

def ready(resources=()):
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        if call("render_queue_status")["editor_idle"]:
            entries={r["save_id"]:r for r in call("list_resources")["resources"]}
            if all(sid in entries and entries[sid]["ready"] for sid in resources):
                return
        time.sleep(.1)
    raise AssertionError("fixture resources not ready")

def export(path,camera,start,end,legacy,cancel=False):
    begin=time.perf_counter_ns()
    request=call("export_video",output_path=str(path),width=960,height=540,fps=30,renderer="quick",
                 camera_save_id=camera,start_frame=start,end_frame=end,include_audio=True,
                 native_mixer_legacy=legacy)
    job=request["job_id"]
    deadline=time.monotonic()+180
    cancelled=False
    while time.monotonic()<deadline:
        status=call("get_export_status",job_id=job,native_mixer_probe=True)
        if status["state"] not in ("starting","running"):
            break
        if cancel and not cancelled and status["frames_done"]>0:
            assert call("cancel_export",job_id=job)["cancel_requested"]
            cancelled=True
        time.sleep(.12)
    else:
        raise AssertionError("native audio export timeout")
    wall=(time.perf_counter_ns()-begin)/1e6
    metrics=status["native_mixer"]
    if cancel:
        assert cancelled and status["state"]=="cancelled" and status["frames_done"]<status["total_frames"],status
        assert metrics["frames"]>0,metrics
        return
    assert status["state"]=="succeeded" and status["frames_done"]==status["total_frames"]==request["total_frames"],status
    assert path.is_file() and path.stat().st_size>0
    streams=json.loads(subprocess.check_output([ffprobe,"-v","error","-count_frames","-show_entries",
        "stream=codec_type,start_time,duration,sample_rate,width,height,nb_read_frames","-of","json",str(path)]))["streams"]
    video=next(s for s in streams if s["codec_type"]=="video")
    audio=next(s for s in streams if s["codec_type"]=="audio")
    assert (video["width"],video["height"],int(video["nb_read_frames"]))==(960,540,request["total_frames"]),video
    assert audio["sample_rate"]=="44100",audio
    duration=request["total_frames"]/30
    assert abs(float(video["duration"])-duration)<=1/30+1e-6,video
    assert abs(float(audio["duration"])-duration)<=1152/44100+1e-6,audio
    packets=json.loads(subprocess.check_output([ffprobe,"-v","error","-show_packets","-show_data_hash","sha256",
        "-show_entries","packet=stream_index,pts,dts,duration,size,data_hash","-of","json",str(path)]))["packets"]
    assert len(packets)>request["total_frames"] and all("data_hash" in p for p in packets),packets[:4]
    decoded_pcm=subprocess.check_output([ffmpeg,"-v","error","-i",str(path),"-map","0:a:0","-f","f32le","-ac","2","-ar","44100","-"])
    decoded_video=subprocess.check_output([ffmpeg,"-v","error","-i",str(path),"-map","0:v:0","-f","framemd5","-"])
    assert len(decoded_pcm)>0 and len(decoded_pcm)%8==0 and len(set(decoded_pcm))>8
    assert metrics["frames"]>0 and metrics["pairs"]>0 and metrics["saturated"]>0 and metrics["plane_frames"]>0,metrics
    proof=(metrics["pcm_sha256"],metrics["frames"],metrics["saturated"],metrics["plane_frames"],
           hashlib.sha256(decoded_pcm).hexdigest(),hashlib.sha256(decoded_video).hexdigest(),packets,streams)
    return proof,(metrics["mix_ms"],wall,metrics["pairs"],metrics["frames"],metrics["saturated"],metrics["plane_frames"],metrics["integer_wraps"],metrics["float_wraps"])

with tempfile.TemporaryDirectory(prefix="native-audio-mix-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    noise=root/"noise.wav"
    rng=random.Random(105123)
    with wave.open(str(noise),"wb") as wav:
        wav.setnchannels(2)
        wav.setsampwidth(2)
        wav.setframerate(44100)
        wav.writeframes(b"".join(struct.pack("<hh",rng.randrange(-30000,30001),rng.randrange(-30000,30001)) for i in range(2205)))
    media=root/"visual-noise.mp4"
    subprocess.run([ffmpeg,"-v","error","-y","-f","lavfi","-i","testsrc2=size=320x180:rate=30:duration=0.5",
                    "-stream_loop","-1","-i",str(noise),"-c:v","mpeg4","-pix_fmt","yuv420p",
                    "-c:a","aac","-t","0.5",str(media)],check=True,timeout=60)
    call("project_action",action="new",name="audio-mix",folder=str(root/"project"))
    sound=call("import_asset",type="sound",path=str(noise))["save_id"]
    ready((sound,))
    texture=call("import_asset",type="texture",path=str(media))["save_id"]
    ready((sound,texture))
    camera=call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,180,4],target=[0,0,0])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    plane=call("create_object",type="surface",name="video plane",values={"SCA_X":3,"SCA_Y":3,"SCA_Z":3})["save_id"]
    call("bind_resource",save_id=plane,resource_save_id=texture,slot="texture")
    audio=call("create_object",type="audio_track",name="noise track")["save_id"]
    call("add_keyframe",save_id=audio,frame=0,values={"SOUND_OBJ":sound,"SOUND_VOLUME":.9,
         "SOUND_PITCH":1,"SOUND_START":.004,"SOUND_END":.2})
    call("set_playback",marker=0,playing=False)
    path=Path(call("project_action",action="save")["path"])
    doc=json.loads(path.read_bytes())
    records={t["id"]:t for t in doc["timelines"]}
    records[plane]["video_start"]=.011
    records[plane]["video_loop"]=True
    records[plane]["video_volume"]=.6
    records[plane]["video_spatial"]=False
    records[plane]["backfaces"]=True
    seed=records[audio]
    assert seed["keyframes"]["0"]["SOUND_OBJ"]==sound,seed
    sourcekey=seed["keyframes"]["0"]
    parent=seed.get("parent")
    root_index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==parent)+1
    occupied=set(records)
    clones=[]
    for n in range(180):
        sid=uuid.uuid4().hex[:len(audio)]
        while sid in occupied: sid=uuid.uuid4().hex[:len(audio)]
        occupied.add(sid)
        t=copy.deepcopy(seed)
        t["id"]=sid
        t["name"]="noise "+str(n)
        t["parent_tree_index"]=root_index+n
        t["audio_spatial"]=n%4==0
        t["audio_radius"]=1000
        t["audio_falloff"]=1
        key=copy.deepcopy(sourcekey)
        if n<32:
            frame=0
        else:
            frame=n%12
            key["SOUND_PITCH"]=(.5,1,1.5,2)[n%4]
            key["SOUND_VOLUME"]=.4+.1*(n%6)
            key["SOUND_START"]=.001*(n%8)
            key["SOUND_END"]=.025*(1+n%8)
        t["keyframes"]={str(frame):key}
        clones.append(t)
    doc["timelines"].extend(clones)
    path.write_text(json.dumps(doc),encoding="utf-8")
    source=path.read_bytes()
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready((sound,texture))
    loaded={}
    offset=0
    while offset is not None:
        page=call("list_timelines",compact=True,limit=256,offset=offset)
        loaded.update({t["save_id"]:t for t in page["timelines"]})
        offset=page["page"]["next_offset"]
    assert not ({t["id"] for t in clones}-set(loaded)),len(loaded)
    call("set_playback",marker=3,playing=False)
    before=call("get_app_state")
    export(root/"cancel.mp4",camera,2,240,False,cancel=True)
    ready((sound,texture))
    order=(True,False,False,True,False,True,True,False)
    expected=None
    rows=[]
    legacy_pairs=direct_pairs=None
    legacy_wraps=direct_wraps=None
    for trial,legacy in enumerate((True,False)+order):
        proof,row=export(root/f"mix-{trial}.mp4",camera,2,18,legacy)
        if expected is None: expected=proof
        assert proof==expected,(trial,proof[:6],expected[:6])
        if legacy:
            if legacy_pairs is None: legacy_pairs=row[2]
            assert row[2]==legacy_pairs
            assert row[6]==0 and row[7]>0,row
            if legacy_wraps is None: legacy_wraps=row[7]
            assert row[7]==legacy_wraps
        else:
            if direct_pairs is None: direct_pairs=row[2]
            assert row[2]==direct_pairs
            assert row[6]>0 and row[7]==0,row
            if direct_wraps is None: direct_wraps=row[6]
            assert row[6]==direct_wraps
        if trial>=2:
            rows.append((legacy,*row))
            print("native integer wrap trial","legacy" if legacy else "direct",*row,flush=True)
        ready((sound,texture))
        state=call("get_app_state")
        for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height","timeline_marker","project_tempo"):
            assert state[key]==before[key],(key,state[key],before[key])
        assert path.read_bytes()==source
    assert direct_pairs==legacy_pairs,(legacy_pairs,direct_pairs)
    assert direct_wraps==legacy_wraps,(legacy_wraps,direct_wraps)
    for legacy in (True,False):
        selected=[r for r in rows if r[0]==legacy]
        print("native integer wrap median","legacy" if legacy else "direct",
              *[statistics.median(r[i] for r in selected) for i in range(1,9)],flush=True)
    call("project_action",action="new",name="audio fixture ended")
    print("native integer wrap: exact raw PCM, encoded packets, decoded output, window boundaries, plane looping and cancellation passed",flush=True)
