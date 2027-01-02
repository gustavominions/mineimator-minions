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
width,height=320,180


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


def row(sid):
    return call("get_timeline",save_id=sid)


def authored(sid):
    return [{k:v for k,v in key.items() if k not in ("id","selected")} for key in row(sid)["keyframes"]]


def key_at(sid,frame):
    return next(key for key in row(sid)["keyframes"] if key["frame"]==frame)


def sample(sid,frame):
    call("set_playback",marker=frame,playing=False)
    data=row(sid)
    return {"world_pos":data["world_pos"],"values":data["values"]}


def render(camera,frame,label):
    state=ready()
    result=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
                renderer="standard",width=width,height=height)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert png[:8]==bytes.fromhex("89504e470d0a1a0a")
    assert struct.unpack(">II",png[16:24])==(width,height)
    assert call("get_app_state")==state
    (root/f"{label}-{frame}.png").write_bytes(png)
    return png


ready()
call("project_action",action="new",name="key creation redo",folder=str(root/"scene"))
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     ambient_color="#FFFFFF",sky_color="#101010",sunlight_strength=0,brightness=1)
camera=call("create_object",type="camera",name="camera",
            values={"POS_X":0,"POS_Y":-80,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-80,8],target=[0,0,8])
assert row(camera)["world_pos"]==[0,-80,8],row(camera)
target=call("create_object",type="cube",name="moving subject",values={"POS_Z":8})["save_id"]
other=call("create_object",type="cube",name="unrelated selection",values={"POS_X":-30,"POS_Z":-8,
            "RGB_MUL":"#2040F0"})["save_id"]
for frame,values in ((0,{"POS_X":-20,"POS_Z":8,"ROT_Z":0,"SCA_X":.75,"RGB_MUL":"#C02020"}),
                     (10,{"POS_X":20,"POS_Z":8,"ROT_Z":90,"SCA_X":1.25,"RGB_MUL":"#20C040"})):
    call("add_keyframe",save_id=target,frame=frame,values=values|{"TRANSITION":"linear"})
plain=authored(target)
other_plain=authored(other)
assert [key["frame"] for key in plain]==[0,10],plain
key10=key_at(target,10)
edit=call("add_keyframe",save_id=target,frame=10,values={"POS_X":24})
assert edit["keyframe_id"]==key10["id"],edit
edited=authored(target)
assert len(edited)==2 and edited[1]["values"]["POS_X"]==24
call("history_action",action="undo")
assert authored(target)==plain
call("set_playback",marker=4,playing=False)
call("select_timelines",save_ids=[other])
call("history_action",action="redo")
state=call("get_app_state")
assert authored(target)==edited and authored(other)==other_plain
assert state["timeline_marker"]==4 and state["selected_save_ids"]==[other],state
call("history_action",action="undo")
assert authored(target)==plain and authored(other)==other_plain
before={f:sample(target,f) for f in (2,5,8)}
assert [before[f]["world_pos"][0] for f in (2,5,8)]==[-12,0,12],before
call("set_playback",marker=5,playing=False)
framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=[target],width=width,height=height)
assert framing["targets"][0]["status"]=="in_frame" and framing["targets"][0]["safe80"],framing
assert all(abs(v-.5)<1e-6 for v in framing["targets"][0]["uv"]),framing
before_png=render(camera,5,"before")
assert render(camera,8,"moving-control")!=before_png
created=call("add_keyframe",save_id=target,frame=5)
original=authored(target)
assert [key["frame"] for key in original]==[0,5,10]
assert [original[0],original[2]]==plain and authored(other)==other_plain
assert key_at(target,5)["id"]==created["keyframe_id"]
original_pose=sample(target,5)
assert original_pose==before[5],(original_pose,before[5])
original_png=render(camera,5,"original")
assert original_png==before_png
saved=call("project_action",action="save")
assert saved["saved"]
path=Path(saved["path"])
initial_bytes=path.read_bytes()
same=call("add_keyframe",save_id=target,frame=5)
assert same["keyframe_id"]==created["keyframe_id"] and authored(target)==original
assert not call("get_app_state")["project_changed"],"existing no-values key was not a no-op"
call("history_action",action="undo")
assert authored(target)==plain and sample(target,5)==before[5]
call("history_action",action="redo")
assert authored(target)==original and sample(target,5)==original_pose
assert render(camera,5,"same-playhead-redo")==original_png

actual={}
poses={}
images={}
for marker in (8,2):
    call("history_action",action="undo")
    assert authored(target)==plain and authored(other)==other_plain
    assert sample(target,marker)==before[marker]
    call("select_timelines",save_ids=[other])
    state=call("get_app_state")
    assert state["timeline_marker"]==marker and state["selected_save_ids"]==[other],state
    call("history_action",action="redo")
    state=call("get_app_state")
    assert state["timeline_marker"]==marker and state["selected_save_ids"]==[other],state
    actual[marker]=authored(target)
    assert [key["frame"] for key in actual[marker]]==[0,5,10]
    assert [actual[marker][0],actual[marker][2]]==plain and authored(other)==other_plain
    poses[marker]=sample(target,5)
    assert actual[marker][1]["values"].get("POS_X",0)==poses[marker]["world_pos"][0]
    images[marker]=render(camera,5,f"redo-from-{marker}")
    assert render(camera,5,f"redo-from-{marker}-repeat")==images[marker]
    assert path.read_bytes()==initial_bytes
assert call("project_action",action="save")["saved"]
actual_bytes=path.read_bytes()
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
assert authored(target)==actual[2] and authored(other)==other_plain
assert sample(target,5)==poses[2]
assert render(camera,5,"reopened")==images[2]
assert path.read_bytes()==actual_bytes and not call("get_app_state")["project_changed"]
report={"framing":framing,"expected_key":original[1],"actual_keys":{m:actual[m][1] for m in actual},
        "expected_pose":original_pose,"actual_poses":poses,
        "original_png":hashlib.sha256(original_png).hexdigest(),
        "actual_png":{m:hashlib.sha256(images[m]).hexdigest() for m in images}}
(root/"report.json").write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
print("NATIVE_KEY_CREATION_REDO_ORACLE",json.dumps(report,sort_keys=True),flush=True)
print("native key creation and same-playhead redo, existing replacement, selection and persistence controls passed",flush=True)
assert all(actual[m]==original and poses[m]==original_pose and images[m]==original_png for m in actual),report
print("native key creation redo restores the exact captured pose independent of playhead",flush=True)
