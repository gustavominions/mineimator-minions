import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="keyframe curve regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result


def curves(timeline):
    data = call("get_timeline", save_id=timeline)
    return {item["frame"]: item["curve"] for item in data["keyframes"]}


def position(timeline, marker):
    call("set_playback", marker=marker, playing=False)
    return call("get_timeline", save_id=timeline)["values"].get("POS_X", 0)


assert call("get_app_state")["assets_ready"]
transitions = call("list_enums")["transitions"]
assert len(transitions) == len(set(transitions))
assert {"linear", "instant", "bezier", "easeinquad"}.issubset(transitions)
with tempfile.TemporaryDirectory(prefix="minions-curves-") as tmp:
    call("project_action", action="new", name="curve-test", folder=tmp)
    timeline = call("create_object", type="cube", name="curve-target")["save_id"]
    call("add_keyframe", save_id=timeline, frame=0, values={"POS_X": 0})
    call("add_keyframe", save_id=timeline, frame=10, values={"POS_X": 80})
    default = {"transition": "linear", "ease_in": [1, 0], "ease_out": [0, 1]}
    assert curves(timeline) == {0: default, 10: default}
    assert abs(position(timeline, 5) - 40) < 1e-6

    edited = call("set_keyframe_curve", save_id=timeline, frame=0,
                  ease_in=[0.25, 0], ease_out=[0.75, 0])
    expected = {"transition": "bezier", "ease_in": [0.25, 0], "ease_out": [0.75, 0]}
    assert edited == dict(expected, frame=0, save_id=timeline, changed=True), edited
    assert curves(timeline) == {0: expected, 10: default}
    assert abs(position(timeline, 5) - 10) < 1e-6
    before = call("get_app_state")
    before_timeline = call("get_timeline", save_id=timeline)
    for bad in (
        {"frame": 8, "transition": "linear"},
        {"frame": 0, "transition": "not-a-transition"},
        {"frame": 0, "ease_in": [-0.1, 1]},
        {"frame": 0, "ease_out": [1.1, 0]},
        {"frame": 0, "ease_in": [0.1, True]},
        {"frame": 0, "ease_in": [0.1]},
        {"frame": 0, "transition": "linear", "ease_in": [0.5, 0]},
        {"frame": 0},
    ):
        call("set_keyframe_curve", save_id=timeline, error=True, **bad)
        assert call("get_app_state") == before
        assert call("get_timeline", save_id=timeline) == before_timeline
    noop = call("set_keyframe_curve", save_id=timeline, frame=0,
                transition="bezier", ease_in=[0.25, 0], ease_out=[0.75, 0])
    assert noop["changed"] is False
    assert call("get_app_state") == before
    assert call("get_timeline", save_id=timeline) == before_timeline

    call("history_action", action="undo")
    assert curves(timeline) == {0: default, 10: default}
    assert abs(position(timeline, 5) - 40) < 1e-6
    call("history_action", action="redo")
    assert curves(timeline) == {0: expected, 10: default}
    assert abs(position(timeline, 5) - 10) < 1e-6

    partial = call("set_keyframe_curve", save_id=timeline, frame=0, ease_out=[0.75, 1.5])
    overshoot = dict(expected, ease_out=[0.75, 1.5])
    assert partial["changed"] is True
    assert curves(timeline) == {0: overshoot, 10: default}
    assert abs(position(timeline, 5) - 55) < 1e-6
    named = call("set_keyframe_curve", save_id=timeline, frame=0, transition="easeinquad")
    assert named["changed"] is True
    assert curves(timeline) == {0: dict(overshoot, transition="easeinquad"), 10: default}
    assert abs(position(timeline, 5) - 20) < 1e-6
    call("history_action", action="undo")
    assert curves(timeline) == {0: overshoot, 10: default}

    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    assert curves(timeline) == {0: overshoot, 10: default}
    assert abs(position(timeline, 0)) < 1e-6
    assert abs(position(timeline, 5) - 55) < 1e-6
    assert abs(position(timeline, 10) - 80) < 1e-6

    other=call("create_object",type="cube",name="retimed second object",values={"POS_Y":20})["save_id"]
    for frame,x in ((0,10),(10,30),(30,50)):
        call("add_keyframe",save_id=other,frame=frame,values={"POS_X":x,"TRANSITION":"linear"})
    call("set_keyframe_channel_curve",save_id=other,frame=0,channel="POS_X",
         ease_in=[0.2,0.1],ease_out=[0.8,0.1])
    camera=call("create_object",type="camera",name="retime camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[40,-160,20],target=[40,0,8])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    call("select_timelines",save_ids=[camera])
    call("set_playback",marker=5,playing=False)
    def images(frame):
        result={}
        for mode in ("standard","realistic"):
            global rid
            rid+=1
            req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                "params":{"name":"render_camera_frame","arguments":{"camera_save_id":camera,"renderer":mode,
                    "frame":frame,"width":192,"height":128,"samples":2}}}).encode(),
                headers={"Content-Type":"application/json","Accept":"application/json"})
            with urllib.request.urlopen(req,timeout=120) as response:
                image=json.load(response)["result"]
            assert not image.get("isError",False),image
            result[mode]=image["content"][1]["data"]
        return result
    def keys(ids=True):
        return {sid:[{k:v for k,v in key.items() if ids or k not in ("id","selected")}
                for key in call("get_timeline",save_id=sid)["keyframes"]] for sid in (timeline,other)}
    snapshot=keys()
    stable_state=call("get_app_state")
    old_images=images(5)
    targets=[{"save_id":sid,"frame":frame} for sid in (timeline,other) for frame in (0,10)]
    for bad in (
        {"targets":targets,"pivot":0,"factor":0.01},
        {"targets":targets,"pivot":0,"factor":3},
        {"targets":targets,"pivot":20,"factor":2},
        {"targets":targets,"pivot":0,"factor":0},
        {"targets":[targets[0],targets[0]],"pivot":0,"factor":2},
        {"targets":[{"save_id":timeline,"frame":99}],"pivot":0,"factor":2},
    ):
        call("retime_keyframes",error=True,**bad)
        assert keys()==snapshot and call("get_app_state")==stable_state
    call("move_keyframes",targets=[{"save_id":timeline,"frame":0,"new_frame":10}],error=True)
    assert keys()==snapshot and call("get_app_state")==stable_state
    moved=call("retime_keyframes",targets=targets,pivot=0,factor=2)
    assert moved["changed"]==2 and moved["undo_grouped"]
    expected={sid:[dict(k,frame=20) if k["frame"]==10 else k for k in items] for sid,items in snapshot.items()}
    assert keys()==expected,(keys(),expected)
    state=call("get_app_state")
    assert state["timeline_marker"]==5 and state["selected_save_ids"]==[camera]
    assert images(10)==old_images
    assert images(5)!=old_images
    call("history_action",action="undo")
    assert keys()==snapshot and images(5)==old_images
    call("history_action",action="redo")
    assert keys()==expected and images(10)==old_images
    explicit=[{"save_id":timeline,"frame":0,"new_frame":20},{"save_id":timeline,"frame":20,"new_frame":0}]
    swapped=call("move_keyframes",targets=explicit)
    assert swapped["changed"]==2 and swapped["undo_grouped"]
    swapped_expected=dict(expected)
    swapped_expected[timeline]=[dict(expected[timeline][1],frame=0),dict(expected[timeline][0],frame=20)]
    assert keys()==swapped_expected
    call("history_action",action="undo")
    assert keys()==expected and images(10)==old_images
    call("history_action",action="redo")
    assert keys()==swapped_expected
    call("history_action",action="undo")
    assert keys()==expected
    save=call("project_action",action="save")
    assert not call("get_app_state")["project_changed"]
    assert call("move_keyframes",targets=[{"save_id":timeline,"frame":20,"new_frame":20}])["changed"]==0
    assert not call("get_app_state")["project_changed"]
    persisted=keys(False)
    call("project_action",action="open",path=save["path"])
    assert keys(False)==persisted and images(10)==old_images
    print("native keyframe retiming, collision checks, exact curves, render and history passed",flush=True)
print("native keyframe curve controls, interpolation, history and persistence verified")
