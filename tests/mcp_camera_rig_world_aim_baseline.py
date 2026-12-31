import argparse
import json
import math
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native camera rig world-target and yaw oracle")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--report", type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                       "params":{"name":name,"arguments":args}}).encode()
    request=urllib.request.Request(url,body,headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(request,timeout=120) as reply:
        result=json.load(reply)
    assert "error" not in result,result
    result=result["result"]
    assert not result.get("isError"),(name,args,result)
    return json.loads(result["content"][0]["text"])


def create(kind,name,values,parent=None):
    args={"type":kind,"name":name,"values":values}
    if parent is not None:
        args["parent_save_id"]=parent
    return call("create_object",**args)["save_id"]


def center(camera,target):
    result=call("get_camera_framing",camera_save_id=camera,target_save_ids=[target],width=320,height=180)
    return result["targets"][0]


def centered(result):
    return (result["status"]=="in_frame" and result["optical_depth"]>0 and result["uv"] is not None
            and all(abs(value-.5)<1e-8 for value in result["uv"]))


assert call("get_app_state")["assets_ready"]
report={}
with tempfile.TemporaryDirectory(prefix="minions-native-camera-rig-") as tmp:
    call("project_action",action="new",name="camera rig world aim oracle",folder=tmp)
    call("set_playback",tempo=30,marker=0,playing=False)
    parent=create("folder","translated group",{"POS_X":80,"POS_Y":40,"POS_Z":20})
    child=create("cube","parented subject",{"POS_X":12,"POS_Y":-8,"POS_Z":16},parent)
    root=create("cube","root subject",{"POS_X":0,"POS_Y":0,"POS_Z":20})
    control=create("camera","native look at control",{"POS_X":0,"POS_Y":-160,"POS_Z":20,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})
    assert call("get_timeline",save_id=child)["world_pos"]==[92,32,36]
    assert call("get_timeline",save_id=root)["world_pos"]==[0,0,20]
    for label,target in (("root",root),("parented",child)):
        call("set_playback",marker=0,playing=False)
        expected=call("get_timeline",save_id=target)["world_pos"]
        rig=call("create_camera_rig",mode="orbit",target_save_id=target,start_frame=0,end_frame=20,
                 steps=3,radius=100,height=25,start_angle=45,end_angle=135)
        camera=rig["camera_save_id"]
        assert rig["frames"]==[0,10,20],rig
        timeline=call("get_timeline",save_id=camera)
        assert all(f in [k["frame"] for k in timeline["keyframes"]] for f in rig["frames"]),timeline
        records=[]
        for frame in rig["frames"]:
            call("set_playback",marker=frame,playing=False)
            pose=call("get_timeline",save_id=camera)
            position=pose["world_pos"]
            projection=center(camera,target)
            direct=call("camera_look_at",camera_save_id=control,pos=position,target_save_id=target,frame=frame)
            call("set_playback",marker=frame,playing=False)
            check=center(control,target)
            assert direct["target"]==expected,(direct,expected)
            assert centered(check),("native look_at reference did not center",frame,check)
            records.append({"frame":frame,"camera_world":position,"rig_projection":projection,
                            "native_look_at_projection":check,"native_look_at_angles":[direct["rot_x"],direct["rot_z"]]})
        report[label]={"expected_target":expected,"reported_target":rig["target"],"frames":records}
    if opts.report:
        opts.report.parent.mkdir(parents=True,exist_ok=True)
        opts.report.write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("native camera rig world aim",json.dumps(report),flush=True)
    assert all(item["reported_target"]==item["expected_target"] and
               all(centered(frame["rig_projection"]) for frame in item["frames"]) for item in report.values()),report
