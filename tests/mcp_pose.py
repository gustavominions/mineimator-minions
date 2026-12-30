import argparse
import copy
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native reusable model rotation pose regression")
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
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def capture(sid):
    return call("capture_pose", save_id=sid)["pose"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-pose-") as directory:
    call("project_action", action="new", name="pose", folder=directory)
    source = call("create_object", type="character", name="source")["save_id"]
    target = call("create_object", type="character", name="target")["save_id"]
    cube = call("create_object", type="cube", name="not-a-rig")["save_id"]
    call("set_playback", playing=False, marker=0)
    original = capture(source)
    assert original == capture(target), original
    assert original["version"] == 1 and original["model"] and original["parts"]
    assert call("project_action", action="save")["saved"]
    assert not call("get_app_state")["project_changed"]
    call("capture_pose", save_id=cube, error=True)
    bad = copy.deepcopy(original)
    bad["model"] += "-wrong"
    call("apply_pose", save_id=target, pose=bad, frame=5, error=True)
    bad = copy.deepcopy(original)
    first = next(iter(bad["parts"]))
    bad["parts"][first]["rotation"] = [1, "bad", 3]
    call("apply_pose", save_id=target, pose=bad, frame=5, error=True)
    bad = copy.deepcopy(original)
    bad["parts"][first]["parent"] = "-wrong"
    call("apply_pose", save_id=target, pose=bad, frame=5, error=True)
    assert capture(target) == original
    assert not call("get_app_state")["project_changed"]

    posed = copy.deepcopy(original)
    posed["parts"][first]["rotation"] = [12, 23, 34]
    result = call("apply_pose", save_id=source, pose=posed, frame=0)
    assert set(result["completed"]) == posed["parts"].keys(), result
    call("set_playback", marker=0)
    actual = capture(source)
    assert actual == posed, actual
    assert capture(target) == original

    result = call("apply_pose", save_id=target, pose=actual, frame=12)
    assert set(result["completed"]) == posed["parts"].keys(), result
    call("set_playback", marker=12)
    assert capture(target) == actual
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    call("set_playback", marker=12)
    assert capture(target) == actual
    call("pose_library", action="capture", save_id=cube, name="invalid", error=True)
    entry = call("pose_library", action="capture", save_id=source, name="standing")
    pose_id = entry["id"]
    assert entry["pose"] == actual
    assert call("pose_library", action="get", pose_id=pose_id) == entry
    assert call("pose_library", action="list")["poses"] == [
        {"id": pose_id, "name": "standing", "model": actual["model"], "parts": len(actual["parts"])}
    ]
    call("pose_library", action="clone", pose_id=pose_id, name="STANDING", error=True)
    clone = call("pose_library", action="clone", pose_id=pose_id, name="duplicate")
    clone_id = clone["id"]
    assert clone_id != pose_id and clone["pose"] == actual
    renamed = call("pose_library", action="rename", pose_id=clone_id, name="alternative")
    assert renamed["id"] == clone_id and renamed["pose"] == actual
    call("history_action", action="undo")
    assert call("pose_library", action="get", pose_id=clone_id) == clone
    call("history_action", action="redo")
    assert call("pose_library", action="get", pose_id=clone_id) == renamed
    call("pose_library", action="delete", pose_id=clone_id)
    call("pose_library", action="get", pose_id=clone_id, error=True)
    call("history_action", action="undo")
    assert call("pose_library", action="get", pose_id=clone_id) == renamed
    call("history_action", action="redo")
    call("pose_library", action="get", pose_id=clone_id, error=True)

    call("apply_pose", save_id=target, pose=original, frame=20)
    call("set_playback", marker=20)
    assert capture(target) == original
    result = call("pose_library", action="apply", pose_id=pose_id, save_id=target, frame=20)
    assert set(result["completed"]) == actual["parts"].keys(), result
    call("set_playback", marker=20)
    assert capture(target) == actual

    saved = call("project_action", action="save")
    project_path = Path(saved["path"])
    document = json.loads(project_path.read_bytes())
    assert document["format"] == 41 and document["pose_library"] == {"version": 1, "poses": [entry]}
    assert "animation_layers" not in document
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    assert call("pose_library", action="get", pose_id=pose_id) == entry
    call("set_playback", marker=20)
    assert capture(target) == actual

    invalid = copy.deepcopy(document)
    invalid["pose_library"]["poses"].append(copy.deepcopy(entry))
    invalid_path = project_path.parent / "invalid-pose.miproject"
    invalid_path.write_text(json.dumps(invalid), encoding="utf-8")
    call("project_action", action="open", path=str(invalid_path), error=True)
    assert call("pose_library", action="get", pose_id=pose_id) == entry
    assert capture(target) == actual

    call("add_keyframe", save_id=cube, frame=0, values={"POS_X": 0})
    call("add_keyframe", save_id=cube, frame=10, values={"POS_X": 10})
    call("set_keyframe_channel_curve", save_id=cube, frame=0, channel="POS_X",
         ease_in=[0.2, 0.8], ease_out=[0.7, 0.1])
    layer_cube = call("create_object", type="cube", name="layer-source")["save_id"]
    call("add_keyframe", save_id=layer_cube, frame=0, values={"POS_X": 1})
    call("add_keyframe", save_id=layer_cube, frame=10, values={"POS_X": 4})
    call("create_animation_layer_clip", save_id=layer_cube, name="layer", start_frame=0, end_frame=10)
    layers_before = call("list_animation_layers", include_keys=True)
    curve_before = call("get_timeline", save_id=cube)["keyframes"]
    saved = call("project_action", action="save")
    document = json.loads(Path(saved["path"]).read_bytes())
    assert document["format"] == 41 and document["pose_library"]["poses"] == [entry]
    assert document["animation_layers"]["clips"]
    encoded_curve = next(t for t in document["timelines"] if t["id"] == cube)["keyframes"]["0"]["CHANNEL_CURVES"]
    assert json.loads(encoded_curve)["POS_X"] == [[0.2, 0.8], [0.7, 0.1]]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    assert call("pose_library", action="get", pose_id=pose_id) == entry
    assert call("list_animation_layers", include_keys=True) == layers_before
    curves_after = call("get_timeline", save_id=cube)["keyframes"]
    assert [(x["frame"], x["values"]) for x in curves_after] == [(x["frame"], x["values"]) for x in curve_before]
    pose_file=Path(directory)/"sample.mipose"
    stable=call("get_app_state")
    saved_pose=call("pose_library",action="export_file",pose_id=pose_id,path=str(pose_file))
    assert saved_pose=={"saved":True,"path":saved_pose["path"],"pose_id":pose_id,"name":entry["name"]}
    assert Path(saved_pose["path"]).resolve()==pose_file.resolve()
    pose_bytes=pose_file.read_bytes()
    assert json.loads(pose_bytes)=={"format":"mineimator-pose","version":1,"name":entry["name"],"pose":actual}
    assert call("get_app_state")==stable
    repeat_file=Path(directory)/"repeat.mipose"
    call("pose_library",action="export_file",pose_id=pose_id,path=str(repeat_file))
    assert repeat_file.read_bytes()==pose_bytes
    for path in (pose_file,Path(directory)/"wrong.json",Path(directory)/"absent"/"file.mipose",Path("relative.mipose")):
        call("pose_library",action="export_file",pose_id=pose_id,path=str(path),error=True)
        assert pose_file.read_bytes()==pose_bytes and call("get_app_state")==stable
    call("pose_library",action="import_file",path=str(pose_file),error=True)
    bad_recipe=copy.deepcopy(actual)
    bad_recipe["parts"][first]["parent"]=first
    for filename,data in {
        "malformed.mipose":b"{broken",
        "large.mipose":b" "*1048577,
        "invalid-utf8.mipose":b"\xff\xfe",
        "future.mipose":json.dumps(dict(json.loads(pose_bytes),version=2)).encode(),
        "cycle.mipose":json.dumps(dict(json.loads(pose_bytes),pose=bad_recipe)).encode(),
        "wrong.json":pose_bytes,
    }.items():
        path=Path(directory)/filename
        path.write_bytes(data)
        call("pose_library",action="import_file",path=str(path),error=True)
        assert call("pose_library",action="get",pose_id=pose_id)==entry and call("get_app_state")==stable
    imported=call("pose_library",action="import_file",path=str(pose_file),name="imported-copy")
    assert imported["id"]!=pose_id and imported["name"]=="imported-copy" and imported["pose"]==actual
    assert capture(target)==actual
    call("history_action",action="undo")
    call("pose_library",action="get",pose_id=imported["id"],error=True)
    assert call("pose_library",action="get",pose_id=pose_id)==entry
    call("history_action",action="redo")
    assert call("pose_library",action="get",pose_id=imported["id"])==imported
    call("history_action",action="undo")
    call("pose_library",action="get",pose_id=imported["id"],error=True)

    call("pose_library", action="delete", pose_id=pose_id)
    saved = call("project_action", action="save")
    document = json.loads(Path(saved["path"]).read_bytes())
    assert document["format"] == 40 and "pose_library" not in document
    assert next(t for t in document["timelines"] if t["id"] == cube)["keyframes"]["0"]["CHANNEL_CURVES"] == encoded_curve
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    assert call("pose_library", action="list")["poses"] == []
    assert call("list_animation_layers", include_keys=True) == layers_before
    print("pose transfer, catalog history, combined persistence and save/reopen passed")
    call("project_action",action="new",name="pose-file-target",folder=directory)
    assert call("pose_library",action="list")["poses"]==[]
    fresh=call("create_object",type="character",name="fresh rig",values={"POS_X":24,"POS_Y":13})["save_id"]
    call("set_playback",marker=0,playing=False)
    initial=capture(fresh)
    before_root=call("get_timeline",save_id=fresh)["values"]
    transfer=call("pose_library",action="import_file",path=str(pose_file))
    assert transfer["id"]!=pose_id and transfer["name"]==entry["name"] and transfer["pose"]==actual
    assert capture(fresh)==initial
    call("pose_library",action="apply",pose_id=transfer["id"],save_id=fresh,frame=10)
    call("set_playback",marker=10,playing=False)
    assert capture(fresh)==actual
    after_root=call("get_timeline",save_id=fresh)["values"]
    assert all(after_root.get(key)==before_root.get(key) for key in ("POS_X","POS_Y","POS_Z","ROT_X","ROT_Y","ROT_Z"))
    saved=call("project_action",action="save")
    assert call("project_action",action="open",path=saved["path"])["loaded"]
    assert call("pose_library",action="get",pose_id=transfer["id"])==transfer and pose_file.read_bytes()==pose_bytes
    call("set_playback",marker=10,playing=False)
    assert capture(fresh)==actual
    print("native pose file canonical export/import, one undo, cross-project compatible rig and placement isolation passed")
