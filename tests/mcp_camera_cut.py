import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native aligned camera cut regression")
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if raw or error else json.loads(result["content"][0]["text"])


def render(camera, mode, frame):
    args = {"renderer": mode, "frame": frame, "width": 192, "height": 128}
    if camera is not None:
        args["camera_save_id"] = camera
    if mode == "realistic":
        args["samples"] = 2
    result = call("render_camera_frame", raw=True, **args)
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", image[16:24]) == (192, 128)
    return hashlib.sha256(image).hexdigest()


def cut(frame):
    return call("get_camera_cut",frame=frame)


def values_without_visibility(timeline):
    result=[]
    for key in timeline["keyframes"]:
        values = dict(key["values"])
        values.pop("VISIBLE",None)
        result.append((key["frame"],values,key["curve"]))
    return result


def active(frame):
    call("set_playback",marker=frame,playing=False)
    return call("get_app_state")["active_camera_save_id"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-camera-cut-") as tmp:
    call("project_action",action="new",name="camera-cut",folder=tmp)
    a=call("create_object",type="camera",name="wide",values={"POS_X":-80,"POS_Y":0,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":90,"CAM_FOV":45})["save_id"]
    b=call("create_object",type="camera",name="close",values={"POS_X":-64,"POS_Y":24,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":90,"CAM_FOV":55})["save_id"]
    cube=call("create_object",type="cube",name="subject",values={"POS_Z":8,"RGB_MUL":"#ff4030"})["save_id"]
    call("create_object",type="cube",name="other subject",values={"POS_Y":24,"POS_Z":8,"RGB_MUL":"#20dd80"})
    call("set_environment",ground_show=False,sky_clouds_show=False)
    for frame in (0,10):
        call("set_timeline_values",save_id=a,frame=frame,values={"VISIBLE":True})
        call("set_timeline_values",save_id=b,frame=frame,values={"VISIBLE":False})
    call("select_timelines",save_ids=[cube])
    assert active(9)==a
    before={sid:call("get_timeline",save_id=sid) for sid in (a,b)}
    assert cut(0)["authored_camera_save_id"]==a and cut(10)["visible_camera_save_ids"]==[a]
    modes=("standard","realistic")
    authored={m:render(a,m,9) for m in modes}
    assert {m:render(None,m,9) for m in modes}==authored
    call("set_timeline_flags",save_id=b,lock=True)
    saved=call("project_action",action="save")
    assert saved["saved"]
    state=call("get_app_state")
    call("set_camera_cut",camera_save_id=b,frame=10,error=True)
    assert call("get_app_state")==state
    call("set_timeline_flags",save_id=b,lock=False)
    call("set_timeline_flags",save_id=b,hide=True)
    saved=call("project_action",action="save")
    assert saved["saved"]
    state=call("get_app_state")
    call("set_camera_cut",camera_save_id=b,frame=10,error=True)
    assert call("get_app_state")==state
    call("set_timeline_flags",save_id=b,hide=False)
    call("set_playback",marker=9,playing=False)
    call("project_action",action="save")
    state=call("get_app_state")
    assert not state["project_changed"]
    for invalid in ({"camera_save_id":cube,"frame":10},{"camera_save_id":b,"frame":9},{"camera_save_id":b,"frame":10.5}):
        call("set_camera_cut",error=True,**invalid)
        assert call("get_app_state")==state
    assert cut(10)["visible_camera_save_ids"]==[a]
    actual=call("set_camera_cut",camera_save_id=b,frame=10)
    assert actual["changed"]==2 and actual["authored_camera_save_id"]==b and actual["visible_camera_save_ids"]==[b] and not actual["selection_override"],actual
    after=call("get_app_state")
    assert after["timeline_marker"]==9 and after["selected_save_ids"]==state["selected_save_ids"] and after["active_camera_save_id"]==a and after["project_changed"]
    for sid in (a,b):
        now=call("get_timeline",save_id=sid)
        assert now["keyframe_count"]==before[sid]["keyframe_count"]
        assert values_without_visibility(now)==values_without_visibility(before[sid])
        assert [key["id"] for key in now["keyframes"]]==[key["id"] for key in before[sid]["keyframes"]]
    assert cut(0)["visible_camera_save_ids"]==[a]
    assert active(9)==a and {m:render(None,m,9) for m in modes}==authored
    assert active(10)==b
    close={m:render(b,m,10) for m in modes}
    assert {m:render(None,m,10) for m in modes}==close and all(close[m]!=authored[m] for m in modes)
    # The historical native policy permits an earlier selected hidden camera to win.
    call("select_timelines",save_ids=[a])
    assert active(10)==a
    overridden=cut(10)
    assert overridden["selection_override"] and overridden["authored_camera_save_id"]==b and overridden["native_camera_with_current_selection"]==a
    assert {m:render(b,m,10) for m in modes}==close
    call("select_timelines",save_ids=[cube])
    assert active(10)==b
    saved=call("project_action",action="save")
    assert saved["saved"]
    assert call("set_camera_cut",camera_save_id=b,frame=10)["changed"]==0 and not call("get_app_state")["project_changed"]
    call("history_action",action="undo")
    assert cut(10)["visible_camera_save_ids"]==[a] and active(10)==a
    call("history_action",action="redo")
    assert cut(10)["visible_camera_save_ids"]==[b] and active(10)==b
    assert {m:render(None,m,10) for m in modes}==close
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    call("select_timelines",save_ids=[cube])
    assert cut(0)["visible_camera_save_ids"]==[a] and cut(10)["visible_camera_save_ids"]==[b]
    assert active(9)==a and {m:render(None,m,9) for m in modes}==authored
    assert active(10)==b and {m:render(None,m,10) for m in modes}==close
    for sid in (a,b):
        assert values_without_visibility(call("get_timeline",save_id=sid))==values_without_visibility(before[sid])
    call("set_timeline_values",save_id=a,frame=20,values={"VISIBLE":True})
    call("set_timeline_values",save_id=a,frame=30,values={"VISIBLE":False})
    call("set_timeline_values",save_id=b,frame=30,values={"VISIBLE":False})
    call("set_timeline_values",save_id=a,frame=40,values={"VISIBLE":True})
    call("set_timeline_values",save_id=b,frame=40,values={"VISIBLE":True})
    call("select_timelines",save_ids=[a])
    call("project_action",action="save")
    state=call("get_app_state")
    before={sid:call("get_timeline",save_id=sid) for sid in (a,b)}
    p1=call("get_camera_cut_sheet",limit=2)
    p2=call("get_camera_cut_sheet",offset=p1["next_offset"],limit=2)
    p3=call("get_camera_cut_sheet",offset=p2["next_offset"],limit=2)
    assert p1["camera_save_ids"]==[a,b] and p1["total"]==5 and p1["next_offset"]==2
    assert p2["next_offset"]==4 and p3["next_offset"] is None
    rows=p1["frames"]+p2["frames"]+p3["frames"]
    assert [row["frame"] for row in rows]==[0,10,20,30,40] and [row["status"] for row in rows]==["exclusive","exclusive","unaligned","no_visible","multiple_visible"]
    assert rows[2]=={"frame":20,"status":"unaligned","missing_camera_save_ids":[b]}
    assert rows[1]["selection_override"] and rows[1]["authored_camera_save_id"]==b
    for row in (rows[0],rows[1],rows[3],rows[4]):
        direct=cut(row["frame"])
        direct.pop("cameras")
        direct.pop("changed")
        assert {k:v for k,v in row.items() if k!="status"}==direct
    assert call("get_camera_cut_sheet",offset=100)["frames"]==[]
    assert call("get_camera_cut_sheet")["frames"]==rows
    for invalid in ({"offset":-1},{"offset":0.5},{"limit":0},{"limit":33},{"limit":"2"},{"extra":True}):
        call("get_camera_cut_sheet",error=True,**invalid)
    assert call("get_app_state")==state
    assert {sid:call("get_timeline",save_id=sid) for sid in (a,b)}==before
    assert all(call("list_modifiers",save_id=sid)["count"]==0 for sid in (a,b))
    mod=call("add_modifier",save_id=b,modifier="frameskip",
             values={"MODIFIER_FRAMESKIP":True,"MODIFIER_FRAMESKIP_VALUE":7})["modifier_save_id"]
    assert [entry["save_id"] for entry in call("list_modifiers",save_id=b)["modifiers"]]==[mod]
    def blocked_cuts():
        call("select_timelines",save_ids=[a])
        assert call("project_action",action="save")["saved"]
        state=call("get_app_state")
        before={sid:call("get_timeline",save_id=sid) for sid in (a,b)}
        call("get_camera_cut_sheet",error=True)
        call("get_camera_cut",frame=10,error=True)
        call("set_camera_cut",camera_save_id=a,frame=10,error=True)
        assert call("get_app_state")==state
        assert {sid:call("get_timeline",save_id=sid) for sid in (a,b)}==before
    blocked_cuts()
    call("set_timeline_flags",save_id=mod,hide=True)
    blocked_cuts()
    call("delete_timeline",save_id=mod)
    call("select_timelines",save_ids=[a])
    call("set_playback",marker=40,playing=False)
    assert call("list_modifiers",save_id=b)["count"]==0
    assert call("get_camera_cut_sheet")["frames"]==rows
    assert cut(10)["visible_camera_save_ids"]==[b]
    print("native cut eligibility ignores transient modifier dirty flags and rejects authored frame skip, including hidden modifiers",flush=True)
    cut_before_lock=cut(10)
    sheet_before_lock=call("get_camera_cut_sheet")
    call("set_timeline_flags",save_id=b,lock=True)
    saved=call("project_action",action="save")
    assert saved["saved"]
    locked=call("get_timeline",save_id=b)
    assert locked["lock"]
    state=call("get_app_state")
    assert cut(10)==cut_before_lock and call("get_camera_cut_sheet")==sheet_before_lock
    assert {mode:render(b,mode,10) for mode in modes}==close
    for sid in (a,b):
        call("set_camera_cut",camera_save_id=sid,frame=10,error=True)
    assert call("get_app_state")==state and call("get_timeline",save_id=b)==locked
    assert call("project_action",action="open",path=saved["path"])["loaded"]
    call("select_timelines",save_ids=[a])
    call("set_playback",marker=40,playing=False)
    locked=call("get_timeline",save_id=b)
    assert locked["lock"]
    state=call("get_app_state")
    assert cut(10)==cut_before_lock and call("get_camera_cut_sheet")==sheet_before_lock
    assert {mode:render(b,mode,10) for mode in modes}==close
    call("set_camera_cut",camera_save_id=b,frame=10,error=True)
    assert call("get_app_state")==state and call("get_timeline",save_id=b)==locked
    print("native locked camera authored inspection exact render and persistence without editing passed",flush=True)
print("native aligned camera cut, preview selection policy, one history action, exact renders and reopen passed",flush=True)
print("native camera cut sheet sorted pages, missing and ambiguous keys, exact single-cut agreement and read-only state passed",flush=True)
