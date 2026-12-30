import argparse
import base64
import hashlib
import json
from pathlib import Path
import statistics
import subprocess
import tempfile
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",type=int,required=True)
args=parser.parse_args()
url=f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid=0

def call(name,/,*,raw=False,**arguments):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                     "params":{"name":name,"arguments":arguments}}).encode()
    req=urllib.request.Request(url,data,{"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=120) as response:
        result=json.load(response)["result"]
    assert not result.get("isError"),(name,arguments,result)
    return result if raw else json.loads(result["content"][0]["text"])

def idle(resource=None):
    limit=time.monotonic()+90
    while time.monotonic()<limit:
        if call("render_queue_status")["editor_idle"]:
            if resource is None or any(r["save_id"]==resource and r["ready"] for r in call("list_resources")["resources"]):
                return
        time.sleep(.1)
    raise AssertionError("video fixture editor/media not ready")

def objects(node,sid):
    if isinstance(node,dict):
        if node.get("id")==sid:
            yield node
        for value in node.values():
            yield from objects(value,sid)
    elif isinstance(node,list):
        for value in node:
            yield from objects(value,sid)

with tempfile.TemporaryDirectory(prefix="native-video-texture-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    clip=root/"visual.mp4"
    subprocess.run(["ffmpeg","-v","error","-y","-f","lavfi","-i","testsrc2=size=1280x720:rate=30:duration=2",
                    "-an","-c:v","mpeg4","-q:v","2","-pix_fmt","yuv420p",str(clip)],
                   check=True,timeout=90)
    call("project_action",action="new",name="native-video-texture",folder=str(root/"project"))
    resource=call("import_asset",path=str(clip),type="texture")["save_id"]
    idle(resource)
    camera=call("create_object",type="camera",name="video camera")["save_id"]
    planes=[]
    for x in (-30,30):
        sid=call("create_object",type="surface",name=f"video plane {x}",
                 values={"POS_X":x,"SCA_X":3,"SCA_Y":3,"SCA_Z":3})["save_id"]
        call("bind_resource",save_id=sid,resource_save_id=resource,slot="texture")
        planes.append(sid)
    call("camera_look_at",save_id=camera,pos=[0,180,4],target=[0,0,0])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    call("set_playback",marker=0,tempo=30,playing=False)
    call("set_render_settings",preset="balanced.mirender",renderer="standard")
    path=Path(call("project_action",action="save")["path"])
    doc=json.loads(path.read_bytes())
    for index,sid in enumerate(planes):
        nodes=list(objects(doc,sid))
        assert len(nodes)==1
        nodes[0]["video_start"]=index*.35
        nodes[0]["video_loop"]=True
        nodes[0]["backfaces"]=True
        nodes[0]["texture_filtering"]=True
    doc.setdefault("render",{}).setdefault("graphics",{})["texture_filtering"]=True
    path.write_text(json.dumps(doc),encoding="utf-8")
    call("project_action",action="open",path=str(path))
    idle(resource)
    source=path.read_bytes()
    before=call("get_app_state")
    order=(True,False,False,True,False,True,True,False)
    sequence=(4,12,12,6,65,66)
    expected={}
    for renderer in ("quick","standard"):
        rows=[]
        for trial,legacy in enumerate((True,False)+order):
            digests=[]
            render_ms=total_ms=texture_ms=wall_ms=0.0
            allocations=reuses=mips=0
            for frame in sequence:
                start=time.perf_counter_ns()
                result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer=renderer,
                            width=960,height=540,frame=frame,remove_background=True,profile=True,
                            native_video_texture_legacy=legacy)
                wall_ms+=(time.perf_counter_ns()-start)/1e6
                meta=json.loads(result["content"][0]["text"])
                data=base64.b64decode(result["content"][1]["data"],validate=True)
                assert meta["width"]==960 and meta["height"]==540 and meta["samples"]==1
                assert meta["bytes"]==len(data)
                digests.append(hashlib.sha256(data).hexdigest())
                texture_ms+=meta["native_video_texture_ms"]
                allocations+=meta["native_video_texture_allocations"]
                reuses+=meta["native_video_texture_reuses"]
                mips+=meta["native_video_texture_mip_uses"]
                render_ms+=meta["timing_ms"]["render"]
                total_ms+=meta["timing_ms"]["total"]
            assert len(set(digests))>=4 and digests[1]==digests[2],(renderer,digests)
            if renderer not in expected:
                expected[renderer]=digests
            assert digests==expected[renderer],(renderer,trial,digests,expected[renderer])
            if legacy:
                assert allocations>0 and reuses==0,(renderer,trial,allocations,reuses)
            else:
                assert reuses>0 and allocations < 12,(renderer,trial,allocations,reuses)
            if renderer=="standard":
                assert mips>0,(renderer,trial,mips)
            if trial>=2:
                row=(legacy,texture_ms,render_ms,total_ms,wall_ms,allocations,reuses,mips)
                rows.append(row)
                print("native video texture trial",renderer,trial-2,"legacy" if legacy else "direct",
                      f"texture_ms {texture_ms:.6f} render_ms {render_ms:.6f} total_ms {total_ms:.6f} wall_ms {wall_ms:.6f} allocations {allocations} reuses {reuses} mip_uses {mips}",flush=True)
        assert [r[0] for r in rows]==list(order)
        for legacy in (True,False):
            selected=[r for r in rows if r[0]==legacy]
            print("native video texture median",renderer,"legacy" if legacy else "direct",
                  *[f"{statistics.median(r[i] for r in selected):.6f}" for i in (1,2,3,4,5,6,7)],flush=True)
        idle(resource)
        state=call("get_app_state")
        for k in ("active_camera_save_id","project_changed","project_video_width","project_video_height","timeline_marker","project_tempo"):
            assert state[k]==before[k],(k,state[k],before[k])
        assert path.read_bytes()==source
    call("project_action",action="open",path=str(path))
    idle(resource)
    for renderer in ("quick","standard"):
        actual=[]
        for frame in sequence:
            result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer=renderer,
                        width=960,height=540,frame=frame,remove_background=True,profile=True,
                        native_video_texture_legacy=False)
            actual.append(hashlib.sha256(base64.b64decode(result["content"][1]["data"],validate=True)).hexdigest())
        assert actual==expected[renderer],(renderer,actual,expected[renderer])
    assert path.read_bytes()==source
print("native video texture reuse: exact independent shared-media planes, forward reverse loop, mipmaps and reopen passed",flush=True)
