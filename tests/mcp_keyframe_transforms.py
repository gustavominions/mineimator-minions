import argparse
import math
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def raw(name, args, error=False):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError")) == error, (name, args, result)
    return result


def call(name, /, **args):
    return json.loads(raw(name, args)["content"][0]["text"])



def keyframes(sid):
    return call("get_timeline",save_id=sid)["keyframes"]


def snapshot(sids, *, include_selection=True, include_ids=True):
    result={}
    for sid in sids:
        keys=keyframes(sid)
        result[sid]=[{k:v for k,v in key.items()
                      if (include_selection or k!="selected") and (include_ids or k!="id")} for key in keys]
    return result


def point(sid):
    return call("get_timeline",save_id=sid)["world_pos"]


def near(a,b):
    assert math.dist(a,b)<1e-6,(a,b)


def key(sid,frame):
    return next(k for k in keyframes(sid) if k["frame"]==frame)


def state():
    app=call("get_app_state")
    return app["timeline_marker"],app["selected_save_ids"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-transform-keys-") as tmp:
    call("project_action",action="new",name="transform keys",folder=tmp)
    root=call("create_object",type="controller",name="root")["save_id"]
    child=call("create_object",type="controller",name="child",parent_save_id=root)["save_id"]
    leaf=call("create_object",type="cube",name="leaf",parent_save_id=child)["save_id"]
    curved=call("create_object",type="cube",name="curve")["save_id"]
    unrelated=call("create_object",type="cube",name="unrelated")["save_id"]
    alternative=call("create_object",type="cube",name="alternative selection")["save_id"]
    locked=call("create_object",type="cube",name="locked")["save_id"]
    human=call("create_object",type="character",name="human")["save_id"]
    for sid,values in (
        (root,{"POS_X":10,"POS_Y":2,"POS_Z":1}),
        (child,{"POS_X":3,"POS_Y":4,"POS_Z":5}),
        (leaf,{"POS_X":1,"POS_Y":2,"POS_Z":3,"RGB_MUL":"#32C060"}),
        (curved,{"POS_X":2,"POS_Y":3,"POS_Z":4,"RGB_MUL":"#A040B0"}),
        (unrelated,{"POS_X":8}),(alternative,{"POS_X":11}),(locked,{"POS_X":9})):
        call("add_keyframe",save_id=sid,frame=0,values={**values,"TRANSITION":"linear"})
        call("add_keyframe",save_id=sid,frame=20,values=values)
    call("set_keyframe_channel_curve",save_id=curved,frame=0,channel="POS_X",
         ease_in=[.2,.4],ease_out=[.8,.6])
    path=Path(call("project_action",action="save")["path"])
    document=json.loads(path.read_bytes())
    model_parts={t["model_part_name"]:t["id"] for t in document["timelines"]
                 if t.get("part_of")==human and "model_part_name" in t}
    left,right=model_parts["left_arm"],model_parts["right_arm"]
    for sid in (left,right):
        call("add_keyframe",save_id=sid,frame=0,values={"ROT_X":3,"ROT_Y":4,"ROT_Z":5})
        call("add_keyframe",save_id=sid,frame=20,values={"ROT_X":6})
    marker=call("create_object",type="controller",name="arm marker",parent_save_id=left,
                values={"POS_X":2,"POS_Y":3,"POS_Z":4})["save_id"]
    call("set_playback",marker=0,playing=False)
    old_marker=point(marker)
    old_world=[point(sid) for sid in (root,child,leaf)]
    call("set_timeline_flags",save_id=locked,lock=True)
    call("select_timelines",save_ids=[unrelated])
    call("set_playback",marker=7.5,playing=False)
    assert call("project_action",action="save")["saved"]
    sids=[root,child,leaf,curved,left,right,unrelated,alternative,locked]
    before=snapshot(sids)
    clean=call("get_app_state")

    target={"save_id":root,"frame":0,"position":[20,5,7]}
    for invalid in (
        [target,target],
        [target,{"save_id":leaf,"frame":99,"rotation":[1,2,3]}],
        [target,{"save_id":left,"frame":0,"rotation":[1,2]}],
        [target,{"save_id":locked,"frame":0,"position":[1,2,3]}],
        [target,{"save_id":child,"frame":0,"rotation":[1,"2",3]}],
        [target,{"save_id":child,"frame":0,"bad":1}],
        [{"save_id":root,"frame":0}],
    ):
        raw("set_keyframe_transforms",{"targets":invalid},error=True)
        assert snapshot(sids)==before and call("get_app_state")==clean
    assert call("set_keyframe_transforms",targets=[{"save_id":root,"frame":0,"position":[10,2,1]}])["changed"]==0
    assert call("get_app_state")==clean

    targets=[target,
             {"save_id":child,"frame":0,"position":[4,6,8],"scale":[2,2,2]},
             {"save_id":leaf,"frame":0,"position":[2,3,4],"rotation":[11,12,13]},
             {"save_id":leaf,"frame":20,"rotation":[17,18,19]},
             {"save_id":left,"frame":0,"rotation":[30,-15,20]},
             {"save_id":right,"frame":0,"rotation":[-10,16,22]},
             {"save_id":curved,"frame":0,"position":[7,8,9],"scale":[2,3,4],"rotation":[1,2,3]},
             {"save_id":root,"frame":20,"position":[10,2,1]}]
    result=call("set_keyframe_transforms",targets=targets)
    assert result["changed"]==7 and result["undo_grouped"] and len(result["targets"])==len(targets),result
    assert state()==(clean["timeline_marker"],clean["selected_save_ids"])
    after=snapshot(sids)
    lookup={(t["save_id"],t["frame"]):t for t in targets}
    names={"position":"POS","rotation":"ROT","scale":"SCA"}
    for sid in sids:
        assert len(after[sid])==len(before[sid])
        for old,new in zip(before[sid],after[sid]):
            assert old["id"]==new["id"] and old["frame"]==new["frame"]
            assert {k:v for k,v in old.items() if k!="values"}=={k:v for k,v in new.items() if k!="values"}
            edit=lookup.get((sid,old["frame"]),{})
            changed_values=set()
            for group,prefix in names.items():
                if group in edit:
                    for k,axis in enumerate("XYZ"):
                        channel=f"{prefix}_{axis}"
                        changed_values.add(channel)
                        default=1 if group=="scale" else 0
                        assert new["values"].get(channel,default)==edit[group][k],(sid,new,edit)
            assert {k:v for k,v in old["values"].items() if k not in changed_values}=={k:v for k,v in new["values"].items() if k not in changed_values}
    assert call("set_keyframe_transforms",targets=targets)["changed"]==0
    assert snapshot(sids)==after and state()==(clean["timeline_marker"],clean["selected_save_ids"])
    call("set_playback",marker=0,playing=False)
    near(point(root),[20,5,7])
    near(point(child),[24,11,15])
    near(point(leaf),[28,17,23])
    assert math.dist(point(marker),old_marker)>1
    new_marker=point(marker)
    call("select_timelines",save_ids=[alternative])
    undo_selection=state()[1]
    assert undo_selection==[alternative]
    assert call("history_action",action="undo")["ok"]
    assert snapshot(sids,include_selection=False)=={sid:[{k:v for k,v in row.items() if k!="selected"} for row in rows] for sid,rows in before.items()}
    assert state()[1]==undo_selection
    for sid,expected in zip((root,child,leaf),old_world):
        near(point(sid),expected)
    near(point(marker),old_marker)
    call("select_timelines",save_ids=[unrelated])
    redo_selection=state()[1]
    assert call("history_action",action="redo")["ok"]
    assert state()[1]==redo_selection
    assert snapshot(sids,include_selection=False)=={sid:[{k:v for k,v in row.items() if k!="selected"} for row in rows] for sid,rows in after.items()}
    near(point(marker),new_marker)
    near(point(leaf),[28,17,23])

    saved=call("project_action",action="save")
    assert saved["saved"]
    final_doc=json.loads(Path(saved["path"]).read_bytes())
    curve_key=next(t for t in final_doc["timelines"] if t["id"]==curved)["keyframes"]["0"]
    assert curve_key["POS_X"]==7 and curve_key["RGB_MUL"]
    semantic=snapshot(sids,include_selection=False,include_ids=False)
    assert call("project_action",action="open",path=saved["path"])["loaded"]
    call("set_playback",marker=0,playing=False)
    assert snapshot(sids,include_selection=False,include_ids=False)==semantic
    near(point(leaf),[28,17,23])
    near(point(marker),new_marker)

print("native grouped local transform keys: nested controllers, model limbs, independent curves, exact existing keys, unrelated selection, one-action undo/redo and persistence passed")
