import argparse
import base64
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import time
import urllib.request

parser=argparse.ArgumentParser(description="native video plane regression for an explicit h264-capable media kit")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--source-media-kit",action="store_true",required=True)
opts=parser.parse_args()
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid=0
def call(name, /, raw=False, **args):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                     "params":{"name":name,"arguments":args}}).encode()
    req=urllib.request.Request(url,data,headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=90) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError",False),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])

def wait(predicate,timeout=120):
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        if value:=predicate():
            return value
        time.sleep(.1)
    raise AssertionError("native video fixture timed out")

def idle():
    return wait(lambda: (s if (s:=call("get_app_state"))["assets_ready"] and
        s["window_state"]=="" and not s["placing"] and not s["timeline_playing"] and
        s["render_queue"]["editor_idle"] else None))

def ready(sid):
    return wait(lambda: next((r for r in call("list_resources")["resources"]
                            if r["save_id"]==sid and r["ready"]),None))

def digest(png):
    return hashlib.sha256(png).hexdigest()

with tempfile.TemporaryDirectory(prefix="native-video-skip-") as tmp:
    root=Path(tmp)
    media=root/"video.mp4"
    subprocess.run(["ffmpeg","-v","error","-f","lavfi","-i","testsrc2=size=1920x1080:rate=120",
        "-t","2","-c:v","libx264","-preset","ultrafast","-threads","2","-g","120",
        "-pix_fmt","yuv420p","-an",str(media)],check=True,timeout=120)
    call("project_action",action="new",name="video-skip",folder=str(root/"project"))
    call("set_playback",tempo=24,marker=0,playing=False)
    cam=call("create_object",type="camera",name="screen camera")["save_id"]
    plane=call("create_object",type="surface",name="video screen",
               values={"SCA_X":5,"SCA_Y":5,"SCA_Z":5})["save_id"]
    call("camera_look_at",save_id=cam,pos=[0,-150,130],target=[0,0,0])
    sentinel=call("create_object",type="folder",name="duration")["save_id"]
    call("add_keyframe",save_id=sentinel,frame=48,values={"POS_X":1})
    call("set_environment",ground_show=False,sky_clouds_show=False)
    resource=call("import_asset",type="texture",path=str(media))["save_id"]
    ready(resource)
    bind=call("bind_resource",save_id=plane,slot="texture",resource_save_id=resource)
    assert bind["ok"] and bind["resource_save_id"]==resource
    call("set_playback",marker=0,playing=False)
    project=Path(call("project_action",action="save")["path"])
    idle()
    source=project.read_bytes()
    base=dict(camera_save_id=cam,renderer="quick",width=320,height=180,remove_background=True)
    def preview(frame):
        result=call("render_camera_frame",raw=True,frame=frame,**base)
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png[:8]==b"\x89PNG\r\n\x1a\n"
        return png
    def sequence(out):
        idle()
        start=call("export_image_sequence",output_directory=str(out),
                   start_frame=0,end_frame=12,fps=24,watermark=False,**base)
        assert start["total_frames"]==12,start
        state=wait(lambda:(s if (s:=call("get_export_status",job_id=start["job_id"]))["state"]
                                 not in ("starting","running") else None))
        assert state["state"]=="succeeded" and state["frames_done"]==12,state
        images=[(out/f"frame_{n:02}.png").read_bytes() for n in range(1,13)]
        assert len(set(images))==12,"video plane was static or not visible"
        idle()
        return images
    def movie(out):
        idle()
        start=call("export_video",output_path=str(out),camera_save_id=cam,renderer="quick",
                   start_frame=0,end_frame=12,fps=24,width=320,height=180,
                   include_audio=False,watermark=False,bitrate=1000000)
        assert start["total_frames"]==12,start
        state=wait(lambda:(s if (s:=call("get_export_status",job_id=start["job_id"]))["state"]
                                 not in ("starting","running") else None))
        assert state["state"]=="succeeded" and state["frames_done"]==12,state
        info=json.loads(subprocess.check_output(["ffprobe","-v","error","-count_frames","-select_streams","v:0",
            "-show_entries","stream=codec_name,width,height,r_frame_rate,nb_read_frames","-of","json",str(out)]))
        stream=info["streams"][0]
        assert (stream["codec_name"],stream["width"],stream["height"],stream["r_frame_rate"],int(stream["nb_read_frames"]))==("h264",320,180,"24/1",12),stream
        raw=subprocess.check_output(["ffmpeg","-v","error","-i",str(out),"-map","0:v:0",
            "-pix_fmt","rgba","-f","rawvideo","-"])
        assert len(raw)==12*320*180*4,len(raw)
        assert len({digest(raw[i*320*180*4:(i+1)*320*180*4]) for i in range(12)})==12
        idle()
        return digest(raw)
    encoded=movie(root/"before.mp4")
    refs=sequence(root/"before")
    selected={j:preview(j) for j in [0,1,5,11,30,47]}
    assert len(set(selected.values()))==len(selected),list(map(digest,selected.values()))
    for j in (0,1,5,11):
        assert refs[j]==selected[j],("sequence-preview",j,digest(refs[j]),digest(selected[j]))
    for j in [47,30,0,11,1,5,5,0]:
        assert preview(j)==selected[j],("seek mismatch",j)
    call("project_action",action="open",path=str(project))
    idle()
    ready(resource)
    assert sequence(root/"after")==refs
    assert movie(root/"after.mp4")==encoded
    print("native media kit H264 movie import and export exact decoded frames",encoded,flush=True)
    for j in [0,47,11]:
        assert preview(j)==selected[j],("reopen mismatch",j)
    assert project.read_bytes()==source
    print("native video plane skip and seek exact PNGs "+json.dumps({"sequence":[digest(p) for p in refs],
          "seek":{str(j):digest(p) for j,p in selected.items()}},sort_keys=True),flush=True)
    call("project_action",action="new",name="video-skip-finished",folder=tmp)
