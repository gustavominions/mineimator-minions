import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
frames=tuple(range(13))
render_frames=(4,5,6,7,8,9,10,11,12)
sample_records=[]


def call(name,/,*,raw=False,**args):
    global rid
    rid+=1
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError",False),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError("native scene not ready")


def authored(sid):
    return [{k:v for k,v in key.items() if k not in ("id","selected")}
            for key in call("get_timeline",save_id=sid)["keyframes"]]


def sample(sid):
    poses={}
    for frame in frames:
        state=call("set_playback",marker=frame,playing=False)
        assert state["timeline_marker"]==frame and state["timeline_repeat_mode"]=="off",state
        row=call("get_timeline",save_id=sid)
        poses[frame]=row["world_pos"]
        sample_records.append({"save_id":sid,"marker":state["timeline_marker"],"length":state["timeline_length"],
                               "repeat":state["timeline_repeat_mode"],"x":row["values"].get("POS_X",0),"world_pos":poses[frame]})
    return poses


def render(camera,frame,label):
    state=ready()
    result=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
                renderer="standard",width=320,height=180)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert png.startswith(bytes.fromhex("89504e470d0a1a0a"))
    assert struct.unpack(">II",png[16:24])==(320,180)
    assert call("get_app_state")==state
    (root/f"{label}-{frame}.png").write_bytes(png)
    return png


def create(name,z,keys):
    sid=call("create_object",type="cube",name=name,values={"POS_X":0,"POS_Y":0,"POS_Z":z,
         "RGB_MUL":"#F04020"})["save_id"]
    for frame,x in keys:
        call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":x,"TRANSITION":"linear"})
    return sid


def modifier(sid):
    result=call("add_modifier",save_id=sid,modifier="frameskip",
                values={"MODIFIER_FRAMESKIP":True,"MODIFIER_FRAMESKIP_VALUE":4})
    assert result["ok"],result
    return result["modifier_save_id"]


ready()
call("project_action",action="new",name="frameskip hold fixture",folder=str(root/"scene"))
initial_repeat=call("get_app_state")["timeline_repeat_mode"]
assert call("set_playback",repeat="off",playing=False)["timeline_repeat_mode"]=="off"
print("NATIVE_FRAMESKIP_REPEAT",initial_repeat,"explicit off",flush=True)
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     ambient_color="#FFFFFF",sky_color="#101010",sunlight_strength=0,brightness=1)
camera=call("create_object",type="camera",name="camera",values={"CAM_FOV":60})["save_id"]
call("camera_look_at",save_id=camera,pos=[40,-180,8],target=[40,0,8])
assert call("get_timeline",save_id=camera)["world_pos"]==[40,-180,8]
target=create("unequal segments",8,((0,0),(5,10),(10,100)))
call("set_playback",marker=0,playing=False)
aligned=create("aligned control",-1000,((0,0),(4,10),(8,100),(12,120)))
call("set_keyframe_curve",save_id=target,frame=5,transition="bezier",ease_in=[.25,0],ease_out=[.75,1])
original=authored(target)
aligned_original=authored(aligned)
assert [k["frame"] for k in original]==[0,5,10],original
assert [k["frame"] for k in aligned_original]==[0,4,8,12],aligned_original
plain=sample(target)
plain_aligned=sample(aligned)
assert [plain[f][0] for f in (0,4,5,10,12)]==[0,8,10,100,100],plain
assert plain[8][0]!=plain[4][0] and plain[8][0]!=plain[10][0]
for frame in (4,8,12):
    call("set_playback",marker=frame,playing=False)
    framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=[target],width=320,height=180)
    assert framing["targets"][0]["status"]=="in_frame" and framing["targets"][0]["safe80"],framing
reference={f:render(camera,f,"plain") for f in (4,8,12)}
assert len(set(reference.values()))==3
mod=modifier(target)
aligned_mod=modifier(aligned)
assert call("get_timeline",save_id=mod)["values"]["MODIFIER_FRAMESKIP_VALUE"]==4
aligned_held=sample(aligned)
held=sample(target)
print("NATIVE_FRAMESKIP_EARLY",json.dumps({"initial_repeat":initial_repeat,"authored":original,"aligned_authored":aligned_original,
      "plain":plain,"plain_aligned":plain_aligned,"held":held,"aligned_held":aligned_held,"samples":sample_records},sort_keys=True),flush=True)
assert [plain_aligned[f][0] for f in (0,4,8,12)]==[0,10,100,120],plain_aligned
assert all(held[f]==plain[f] for f in (0,4,8,12)),held
assert authored(target)==original and authored(aligned)==aligned_original
actual={f:render(camera,f,"held") for f in render_frames}
assert all(actual[f]==reference[f] for f in (4,8,12))
call("set_timeline_values",save_id=mod,values={"MODIFIER_FRAMESKIP":False})
assert sample(target)==plain
for f in (4,8,12):
    assert render(camera,f,"disabled")==reference[f]
call("history_action",action="undo")
assert sample(target)==held
assert all(render(camera,f,"undo")==actual[f] for f in (5,10))
call("history_action",action="redo")
assert sample(target)==plain
call("history_action",action="undo")
assert sample(target)==held and authored(target)==original
saved=call("project_action",action="save")
assert saved["saved"]
path=Path(saved["path"])
source=path.read_bytes()
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
assert sample(target)==held and sample(aligned)==aligned_held
assert authored(target)==original and authored(aligned)==aligned_original
assert all(render(camera,f,"reopened")==actual[f] for f in render_frames)
assert path.read_bytes()==source and not call("get_app_state")["project_changed"]
report={"plain":plain,"held":held,"aligned":aligned_held,
        "reference_png":{f:hashlib.sha256(p).hexdigest() for f,p in reference.items()},
        "held_png":{f:hashlib.sha256(p).hexdigest() for f,p in actual.items()}}
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_FRAMESKIP_BUCKET_ORACLE",json.dumps(report,sort_keys=True),flush=True)
print("native frameskip disabled control, history and reopen verified",flush=True)
assert all(aligned_held[f]==plain_aligned[f//4*4] for f in frames),report
print("native frameskip aligned boundaries, disabled control, history and reopen verified",flush=True)
assert all(held[f]==plain[f//4*4] for f in frames),report
assert all(actual[f]==reference[f//4*4] for f in render_frames),report
existing=next(k for k in call("get_timeline",save_id=target)["keyframes"] if k["frame"]==5)
call("set_timeline_values",save_id=target,frame=5,values={"POS_X":20})
edited=authored(target)
assert [k["frame"] for k in edited]==[0,5,10]
assert next(k for k in call("get_timeline",save_id=target)["keyframes"] if k["frame"]==5)["id"]==existing["id"]
assert edited[1]["values"]["POS_X"]==20 and [edited[0],edited[2]]==[original[0],original[2]]
edited_held=sample(target)
assert all(edited_held[f][0]==16 for f in (4,5,6,7)),edited_held
call("history_action",action="undo")
assert authored(target)==original and sample(target)==held
call("history_action",action="redo")
assert authored(target)==edited and sample(target)==edited_held
call("history_action",action="undo")
assert authored(target)==original and sample(target)==held and path.read_bytes()==source
print("native frameskip holds the sampled pose across authored key boundaries",flush=True)
