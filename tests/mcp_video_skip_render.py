import argparse
import base64
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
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
    for j in [0,47,11]:
        assert preview(j)==selected[j],("reopen mismatch",j)
    assert project.read_bytes()==source
    hashes={"sequence":[digest(p) for p in refs],"seek":{str(j):digest(p) for j,p in selected.items()}}
    expected={"seek":{"0":"cba766a10d6e7395c2bc3fc7524bbcc9c4d76256e000d32280735bc8ba11c775","1":"6f7a5666baaf230244f162ce6128405f80f58fbee4d944d9198803974fc76194","5":"e63584a495215e19df4a1a80e71fe9a92fcc897ac2b36ddbdffc9753d8fc4340","11":"d20cf347aefa9f7cde8d8bfb15db033bc8ea7c0fa06b41cd26bd45da24ac04b5","30":"c36dc5e70e90c745e01389fbfb937b90baa432a521c0baa23a84b9af5e72abd4","47":"619336c7cfe0ded8e976b66a7db05227de4658b819feda58b2bd156d66a12e34"},"sequence":["cba766a10d6e7395c2bc3fc7524bbcc9c4d76256e000d32280735bc8ba11c775","6f7a5666baaf230244f162ce6128405f80f58fbee4d944d9198803974fc76194","939e2a635ded3879d5706d6fbd128654af7c06cd908d2b5e04eae6ce26d05b81","17c13c017b1b26d6fac7175faee5e63dc162cfc7b27f5fb1c722e721d89c70a9","6437301454a031533361703c93cefde4438f021e443bfb8dc4a78ad86cd07f18","e63584a495215e19df4a1a80e71fe9a92fcc897ac2b36ddbdffc9753d8fc4340","cd9785811768c1569a088562b8f4208b48d8b05c416e2d48378656b6e6666f09","f51abeef59fbeb7bd08eeb500e2bb3612ac3d74c8e3acbeeaf88b66fca2571c6","ecab33e432da8b27e3712f9c765304cec938cb9e30f65702356798669dc81925","d48668bbaf82864220851e8ad1e15a4961a11b82efcef7e8c3b1df920f182123","165aedc344b44e47938fe490a5f2c634f049b242ea98e688342c095de35ca716","d20cf347aefa9f7cde8d8bfb15db033bc8ea7c0fa06b41cd26bd45da24ac04b5"]}
    assert hashes==expected,("baseline PNG digest mismatch",hashes,expected)
    print("native video plane skip and seek exact PNGs "+json.dumps(hashes,sort_keys=True),flush=True)
    call("project_action",action="new",name="video-skip-finished",folder=tmp)
