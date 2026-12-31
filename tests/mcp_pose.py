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
    part_ids=call("mirror_pose",save_id=target,pose=actual)["part_save_ids"]
    names=list(actual["parts"])
    assert len(names)>=2
    curve_source=call("project_action",action="save")
    assert curve_source["saved"]
    curve_path=Path(curve_source["path"]).with_name("grouped-pose-curve.miproject")
    curve_document=json.loads(Path(curve_source["path"]).read_bytes())
    curve_document["format"]=40
    limb=next(row for row in curve_document["timelines"] if row["id"]==part_ids[names[0]])
    independent_curve={"ROT_X":[[0.2,0.8],[0.7,0.1]]}
    limb["keyframes"]["12"]["CHANNEL_CURVES"]=json.dumps(independent_curve,separators=(",",":"))
    curve_path.write_text(json.dumps(curve_document),encoding="utf-8")
    assert call("project_action",action="open",path=str(curve_path))["loaded"]
    call("set_playback",marker=12,playing=False)
    assert capture(target)==actual
    authored=next(key for key in call("get_timeline",save_id=part_ids[names[0]])["keyframes"] if key["frame"]==12)
    assert authored["channel_curves"]==independent_curve
    def native_keys():
        return {name:[{k:v for k,v in key.items() if k!="selected"} for key in
                      call("get_timeline",save_id=sid)["keyframes"]] for name,sid in part_ids.items()}
    before_keys=native_keys()
    different=copy.deepcopy(actual)
    different["parts"][names[0]]["rotation"]=[27,14,5]
    different["parts"][names[1]]["rotation"]=[-11,8,21]
    call("select_timelines",save_ids=[cube])
    call("set_playback",marker=5,playing=False)
    before_selection=call("get_app_state")["selected_save_ids"]
    failed=call("get_app_state")
    call("apply_pose",save_id=target,pose=different,frame=999,grouped=True,error=True)
    call("apply_pose",save_id=target,pose=different,frame=12,grouped="yes",error=True)
    assert native_keys()==before_keys and call("get_app_state")==failed
    grouped=call("apply_pose",save_id=target,pose=different,frame=12,grouped=True)
    assert grouped["undo_grouped"] and grouped["changed_parts"]>=2 and set(grouped["completed"])==set(names)
    assert call("get_app_state")["selected_save_ids"]==before_selection
    assert call("get_app_state")["timeline_marker"]==5
    call("set_playback",marker=12,playing=False)
    assert capture(target)==different
    grouped_keys=native_keys()
    assert call("apply_pose",save_id=target,pose=different,frame=12,grouped=True)["changed_parts"]==0
    call("history_action",action="undo")
    assert native_keys()==before_keys and capture(target)==actual
    call("history_action",action="redo")
    assert native_keys()==grouped_keys and capture(target)==different
    call("history_action",action="undo")
    assert native_keys()==before_keys and capture(target)==actual
    serial=call("apply_pose",save_id=target,pose=different,frame=12)
    assert not serial["undo_grouped"] and capture(target)==different
    expected_rotations={part: row["rotation"] for part,row in different["parts"].items()}
    assert serial["requested_rotations"]==expected_rotations and serial["applied_rotations"]==expected_rotations
    assert serial["clamped_parts"]==[]
    assert native_keys()==grouped_keys
    call("apply_pose",save_id=target,pose=actual,frame=12)
    assert native_keys()==before_keys and capture(target)==actual
    print("native grouped pose existing keys, exact serial parity, selection, history and no-op passed",flush=True)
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
    bom_file=Path(directory)/"bom.mipose"
    bom_bytes=b"\xef\xbb\xbf"+pose_bytes
    bom_file.write_bytes(bom_bytes)
    invalid_bom_name=json.dumps(dict(json.loads(pose_bytes),name="invalid-utf8")).encode().replace(b"invalid-utf8",b"\xff",1)
    for filename,data in {
        "bom-only.mipose":b"\xef\xbb\xbf",
        "double-bom.mipose":b"\xef\xbb\xbf"+bom_bytes,
        "bom-invalid-utf8.mipose":b"\xef\xbb\xbf"+invalid_bom_name,
        "bom-oversize.mipose":b"\xef\xbb\xbf"+b" "*1048574,
    }.items():
        path=Path(directory)/filename
        path.write_bytes(data)
        call("pose_library",action="import_file",path=str(path),name="invalid-import",error=True)
        assert call("pose_library",action="get",pose_id=pose_id)==entry and call("get_app_state")==stable
    before_bom=call("pose_library",action="list")
    bom_imported=call("pose_library",action="import_file",path=str(bom_file),name="bom-copy")
    assert bom_imported["id"]!=pose_id and bom_imported["name"]=="bom-copy" and bom_imported["pose"]==actual
    assert capture(target)==actual and call("pose_library",action="get",pose_id=pose_id)==entry
    call("history_action",action="undo")
    assert call("pose_library",action="list")==before_bom
    call("history_action",action="redo")
    assert call("pose_library",action="get",pose_id=bom_imported["id"])==bom_imported
    call("history_action",action="undo")
    assert call("pose_library",action="list")==before_bom
    assert pose_file.read_bytes()==repeat_file.read_bytes()==pose_bytes and bom_file.read_bytes()==bom_bytes
    print("native pose import accepts single UTF-8 BOM with strict history and unchanged source")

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
    transfer=call("pose_library",action="import_file",path=str(bom_file))
    assert transfer["id"]!=pose_id and transfer["name"]==entry["name"] and transfer["pose"]==actual
    assert capture(fresh)==initial
    applied=call("pose_library",action="apply",pose_id=transfer["id"],save_id=fresh,frame=10)
    expected_rotations={part: row["rotation"] for part,row in actual["parts"].items()}
    assert applied["requested_rotations"]==expected_rotations and applied["applied_rotations"]==expected_rotations
    assert applied["clamped_parts"]==[]
    print("native pose MCP authored rotation feedback passed",flush=True)
    call("set_playback",marker=10,playing=False)
    assert capture(fresh)==actual
    after_root=call("get_timeline",save_id=fresh)["values"]
    assert all(after_root.get(key)==before_root.get(key) for key in ("POS_X","POS_Y","POS_Z","ROT_X","ROT_Y","ROT_Z"))
    saved=call("project_action",action="save")
    assert call("project_action",action="open",path=saved["path"])["loaded"]
    assert call("pose_library",action="get",pose_id=transfer["id"])==transfer and pose_file.read_bytes()==pose_bytes
    assert bom_file.read_bytes()==bom_bytes
    call("set_playback",marker=10,playing=False)
    assert capture(fresh)==actual
    print("native pose file canonical export/import, one undo, cross-project compatible rig and placement isolation passed")
