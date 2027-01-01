import argparse
import base64
import hashlib
import json
import struct
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="batch keyframe regression test for a disposable editor")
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


def document():
    return call("list_animation_layers", include_keys=True)


def track(target):
    for item in document()["tracks"]:
        if item["target"] == target:
            return item["layers"]
    return []


def persistent_keys(timeline):
    return [(key["frame"], key["values"]) for key in timeline["keyframes"]]


def x_at(target, marker):
    call("set_playback", marker=marker, playing=False)
    return call("get_timeline", save_id=target)["world_pos"][0]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-animation-layers-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="layer-test", folder=tmp)
    call("set_playback", tempo=30, playing=False)
    source = call("create_object", type="cube", name="clip-source")["save_id"]
    target = call("create_object", type="cube", name="layer-target")["save_id"]
    other = call("create_object", type="cube", name="selection-control")["save_id"]
    for frame, x in ((0, 11), (10, 21)):
        call("set_timeline_values", save_id=source, frame=frame,
             values={"POS_X": x, "TRANSITION": "linear"})
    call("set_timeline_values", save_id=target, values={"POS_X": 1})
    call("set_playback", tempo=60, marker=0, playing=False)
    baseline = call("get_timeline", save_id=target)
    base_x = baseline["world_pos"][0]
    call("set_playback", tempo=30, marker=0, playing=False)
    call("select_timelines", save_ids=[other])
    selected = call("get_app_state")["selected_save_ids"]
    clip = call("create_animation_layer_clip", save_id=source, name="walk", start_frame=0, end_frame=10)["clip_id"]
    unused = call("create_animation_layer_clip", save_id=source, name="unused", start_frame=0, end_frame=10)["clip_id"]
    assert call("get_app_state")["selected_save_ids"] == selected
    call("set_playback", tempo=60, marker=0, playing=False)
    layer = call("set_animation_layer", save_id=target, clip_id=clip, start_frame=4, weight=0.5, mask=7)["layer_id"]
    assert call("get_app_state")["timeline_length"] == 24
    assert call("get_app_state")["selected_save_ids"] == selected
    call("set_timeline_values", save_id=other, frame=50, values={"POS_X": 5})
    for marker, delta in ((4, 5), (14, 7.5), (24, 10), (25, 0), (14, 7.5), (14, 7.5), (0, 0)):
        assert abs(x_at(target, marker) - (base_x + delta)) < 1e-6, marker
        assert call("get_timeline", save_id=target)["keyframes"] == baseline["keyframes"]

    call("set_playback", marker=14, playing=False)
    second = call("set_animation_layer", save_id=target, clip_id=clip, start_frame=14, weight=1, mask=7)["layer_id"]
    assert abs(x_at(target, 14) - (base_x + 10)) < 1e-6
    assert [item["id"] for item in track(target)] == [layer, second]
    call("history_action", action="undo")
    assert [item["id"] for item in track(target)] == [layer]
    assert abs(x_at(target, 14) - (base_x + 7.5)) < 1e-6
    call("history_action", action="redo")
    assert [item["id"] for item in track(target)] == [layer, second]
    assert abs(x_at(target, 14) - (base_x + 10)) < 1e-6

    call("set_animation_layer", save_id=target, clip_id=clip, layer_id=second, start_frame=14, enabled=False)
    assert abs(x_at(target, 14) - (base_x + 7.5)) < 1e-6
    call("remove_animation_layer", save_id=target, layer_id=second)
    assert [item["id"] for item in track(target)] == [layer]
    call("history_action", action="undo")
    assert [item["id"] for item in track(target)] == [layer, second]
    call("history_action", action="redo")
    assert [item["id"] for item in track(target)] == [layer]

    call("set_playback", marker=14, playing=False)
    call("select_timelines", save_ids=[other])
    selected_before_rename = call("get_app_state")["selected_save_ids"]
    before_rename = document()
    before_x = x_at(target, 14)
    call("project_action", action="save")
    assert not call("get_app_state")["project_changed"]
    for arguments in ({"clip_id": "missing", "new_name": "x"},
                      {"clip_id": clip, "new_name": "   "},
                      {"clip_id": clip, "new_name": "x" * 257},
                      {"clip_id": clip, "new_name": 123},
                      {"clip_id": 123, "new_name": "x"}):
        call("rename_animation_layer_clip", error=True, **arguments)
        assert document() == before_rename and not call("get_app_state")["project_changed"]
    renamed = call("rename_animation_layer_clip", clip_id=clip, new_name="  walk cycle  ")
    assert renamed == {"clip_id": clip, "name": "walk cycle", "changed": True}, renamed
    expected_rename = json.loads(json.dumps(before_rename))
    for item in expected_rename["clips"]:
        if item["id"] == clip:
            item["name"] = "walk cycle"
    assert document() == expected_rename
    assert [item["id"] for item in track(target)] == [layer] and x_at(target, 14) == before_x
    assert call("get_app_state")["selected_save_ids"] == selected_before_rename
    call("project_action", action="save")
    no_op = call("rename_animation_layer_clip", clip_id=clip, new_name=" walk cycle ")
    assert no_op == {"clip_id": clip, "name": "walk cycle", "changed": False}
    assert not call("get_app_state")["project_changed"] and document() == expected_rename
    call("select_timelines", save_ids=[source])
    call("history_action", action="undo")
    assert document() == before_rename and x_at(target, 14) == before_x
    call("select_timelines", save_ids=[other])
    call("history_action", action="redo")
    assert document() == expected_rename and x_at(target, 14) == before_x

    before = document()
    call("delete_animation_layer_clip", clip_id=clip, error=True)
    assert document() == before
    dup = call("duplicate_timeline", save_id=target)["save_id"]
    assert dup != target and track(dup) == track(target)
    call("history_action", action="undo")
    assert not track(dup)
    call("history_action", action="redo")
    assert track(dup) == track(target)
    call("delete_timeline", save_id=dup)
    assert not track(dup)
    call("history_action", action="undo")
    assert track(dup) == track(target)
    call("history_action", action="redo")
    assert not track(dup)

    expected = document()
    path = Path(call("project_action", action="save")["path"])
    saved = json.loads(path.read_text(encoding="utf-8"))
    assert saved["format"] == 39 and saved["animation_layers"]["version"] == 1
    call("project_action", action="open", path=str(path))
    assert document() == expected
    assert abs(x_at(target, 14) - (base_x + 7.5)) < 1e-6
    reopened = call("get_timeline", save_id=target)
    assert persistent_keys(reopened) == persistent_keys(baseline), (reopened["keyframes"], baseline["keyframes"])
    assert reopened["values"] == baseline["values"], (reopened["values"], baseline["values"])

    clip_file=root/"walk.miclip"
    original_clip=next(item for item in document()["clips"] if item["id"]==clip)
    original_content={k:v for k,v in original_clip.items() if k!="id"}
    stable=call("get_app_state")
    exported=call("export_animation_layer_clip",clip_id=clip,path=str(clip_file))
    assert exported=={"saved":True,"path":exported["path"],"clip_id":clip,"name":original_content["name"]}
    assert Path(exported["path"]).resolve()==clip_file.resolve()
    clip_bytes=clip_file.read_bytes()
    assert json.loads(clip_bytes)=={"format":"mineimator-layer-clip","version":1,"clip":original_content}
    assert call("get_app_state")==stable
    copy_file=root/"walk-copy.miclip"
    call("export_animation_layer_clip",clip_id=clip,path=str(copy_file))
    assert copy_file.read_bytes()==clip_bytes
    for bad in (clip_file,root/"wrong.json",root/"missing"/"new.miclip",Path("relative.miclip")):
        call("export_animation_layer_clip",clip_id=clip,path=str(bad),error=True)
        assert clip_file.read_bytes()==clip_bytes and call("get_app_state")==stable
    for filename,data in {
        "malformed.miclip":b"{broken",
        "large.miclip":b" "*131073,
        "bad-utf8.miclip":b"\xff\xfe",
        "future.miclip":json.dumps(dict(json.loads(clip_bytes),version=2)).encode(),
        "zero-tempo.miclip":json.dumps(dict(json.loads(clip_bytes),clip=dict(original_content,tempo=0))).encode(),
        "bad-keys.miclip":json.dumps(dict(json.loads(clip_bytes),clip=dict(original_content,keys=[]))).encode(),
        "wrong.json":clip_bytes,
    }.items():
        bad=root/filename
        bad.write_bytes(data)
        call("import_animation_layer_clip",path=str(bad),error=True)
        assert call("get_app_state")==stable and document()==expected
    bom_file=root/"walk-bom.miclip"
    bom_bytes=b"\xef\xbb\xbf"+clip_bytes
    bom_file.write_bytes(bom_bytes)
    invalid_bom_name=json.dumps(dict(json.loads(clip_bytes),clip=dict(original_content,name="invalid-utf8"))).encode().replace(b"invalid-utf8",b"\xff",1)
    for filename,data in {
        "bom-only.miclip":b"\xef\xbb\xbf",
        "double-bom.miclip":b"\xef\xbb\xbf"+bom_bytes,
        "bom-invalid-utf8.miclip":b"\xef\xbb\xbf"+invalid_bom_name,
        "bom-oversize.miclip":b"\xef\xbb\xbf"+b" "*131070,
    }.items():
        bad=root/filename
        bad.write_bytes(data)
        call("import_animation_layer_clip",path=str(bad),name="invalid-import",error=True)
        assert call("get_app_state")==stable and document()==expected
    bom_imported=call("import_animation_layer_clip",path=str(bom_file),name="bom imported walk")
    bom_id=bom_imported["clip_id"]
    assert bom_id not in (clip,unused) and bom_imported["tempo"]==original_content["tempo"]
    expected_bom=json.loads(json.dumps(expected))
    expected_bom["clips"].append(dict(original_content,id=bom_id,name="bom imported walk"))
    expected_bom["clips"].sort(key=lambda item:item["id"])
    assert document()==expected_bom
    assert persistent_keys(call("get_timeline",save_id=target))==persistent_keys(baseline)
    call("history_action",action="undo")
    assert document()==expected
    call("history_action",action="redo")
    assert document()==expected_bom
    call("history_action",action="undo")
    assert document()==expected and persistent_keys(call("get_timeline",save_id=target))==persistent_keys(baseline)
    assert clip_file.read_bytes()==copy_file.read_bytes()==clip_bytes and bom_file.read_bytes()==bom_bytes
    print("native animation clip import accepts single UTF-8 BOM with strict history and unchanged source",flush=True)
    previous_track=track(target)
    assert [item["id"] for item in previous_track]==[layer]
    previous_keys=persistent_keys(call("get_timeline",save_id=target))
    assert previous_keys==persistent_keys(baseline)
    imported=call("import_animation_layer_clip",path=str(clip_file),name="imported walk")
    imported_id=imported["clip_id"]
    assert imported_id not in (clip,unused) and imported["tempo"]==original_content["tempo"]
    assert next(item for item in document()["clips"] if item["id"]==imported_id)==dict(original_content,id=imported_id,name="imported walk")
    expected_imported=json.loads(json.dumps(expected))
    expected_imported["clips"].append(dict(original_content,id=imported_id,name="imported walk"))
    expected_imported["clips"].sort(key=lambda item:item["id"])
    assert document()==expected_imported, (document(),expected_imported)
    assert track(target)==previous_track and persistent_keys(call("get_timeline",save_id=target))==previous_keys
    call("history_action",action="undo")
    assert document()==expected and persistent_keys(call("get_timeline",save_id=target))==previous_keys
    call("history_action",action="redo")
    assert document()==expected_imported and track(target)==previous_track
    assert persistent_keys(call("get_timeline",save_id=target))==previous_keys
    call("history_action",action="undo")
    assert document()==expected and persistent_keys(call("get_timeline",save_id=target))==previous_keys

    call("remove_animation_layer", save_id=target, layer_id=layer)
    call("delete_animation_layer_clip", clip_id=clip)
    call("delete_animation_layer_clip", clip_id=unused)
    assert document()["clips"] == [] and document()["tracks"] == []
    path = Path(call("project_action", action="save")["path"])
    saved38 = json.loads(path.read_text(encoding="utf-8"))
    assert saved38["format"] == 38 and "animation_layers" not in saved38
    call("project_action", action="open", path=str(path))
    assert document()["clips"] == [] and document()["tracks"] == []
    assert abs(x_at(target, 14) - base_x) < 1e-6

    # An ordinary inconsistent clip document must not replace the current scene.
    saved["animation_layers"]["clips"] = []
    bad = root / "missing-clip.miproject"
    bad.write_text(json.dumps(saved), encoding="utf-8")
    state = call("get_app_state")
    before_invalid = call("get_timeline", save_id=target)
    assert persistent_keys(before_invalid) == persistent_keys(baseline), (before_invalid["keyframes"], baseline["keyframes"])
    assert before_invalid["values"] == baseline["values"], (before_invalid["values"], baseline["values"])
    call("project_action", action="open", path=str(bad), error=True)
    assert call("get_app_state")["project_file"] == state["project_file"]
    assert document()["clips"] == [] and document()["tracks"] == []
    assert call("get_timeline", save_id=target) == before_invalid
    call("project_action",action="new",name="layer-file-target",folder=tmp)
    call("set_playback",tempo=60,marker=0,playing=False)
    fresh=call("create_object",type="cube",name="fresh layer target")["save_id"]
    call("set_timeline_values",save_id=fresh,frame=0,values={"POS_X":1})
    camera=call("create_object",type="camera",name="layer camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[-100,-70,50],target=[0,0,0])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    before_keys=persistent_keys(call("get_timeline",save_id=fresh))
    assert [frame for frame,_ in before_keys]==[0],before_keys
    before_values=call("get_timeline",save_id=fresh)["values"]
    imported=call("import_animation_layer_clip",path=str(bom_file))
    imported_id=imported["clip_id"]
    assert imported_id!=clip and imported["tempo"]==30 and imported["length"]==10
    assert document()["tracks"]==[] and persistent_keys(call("get_timeline",save_id=fresh))==before_keys
    call("history_action",action="undo")
    assert document()["clips"]==[]
    call("history_action",action="redo")
    assert document()["clips"]==[dict(original_content,id=imported_id)]
    assert document()["tracks"]==[]
    repeat=call("set_animation_layer",save_id=fresh,clip_id=imported_id,start_frame=4,weight=0.5,mask=1,cycles=3)["layer_id"]
    assert abs(x_at(fresh,14)-8.5)<1e-6 and abs(x_at(fresh,34)-8.5)<1e-6 and abs(x_at(fresh,54)-8.5)<1e-6
    def images():
        hashes={}
        for renderer in ("standard","realistic"):
            req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":99999,"method":"tools/call",
                "params":{"name":"render_camera_frame","arguments":{"camera_save_id":camera,"renderer":renderer,
                    "frame":14,"width":192,"height":128,"samples":2}}}).encode(),
                headers={"Content-Type":"application/json","Accept":"application/json"})
            with urllib.request.urlopen(req,timeout=120) as response:
                reply=json.load(response)["result"]
            assert not reply.get("isError",False),reply
            png=base64.b64decode(reply["content"][1]["data"],validate=True)
            assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II",png[16:24])==(192,128)
            hashes[renderer]=hashlib.sha256(png).hexdigest()
        return hashes
    assert persistent_keys(call("get_timeline",save_id=fresh))==before_keys
    call("set_playback",marker=14,playing=False)
    layered=images()
    layered_track=track(fresh)
    layered_world=call("get_timeline",save_id=fresh)["world_pos"]
    layered_document=document()
    assert layered_track[0]["cycles"]==3
    call("set_animation_layer",save_id=fresh,clip_id=imported_id,layer_id=repeat,start_frame=4,enabled=False)
    disabled=images()
    assert all(disabled[mode]!=layered[mode] for mode in layered)
    disabled_document=document()
    call("set_timeline_values",save_id=fresh,frame=0,values={"POS_X":8.5})
    baked_keys=persistent_keys(call("get_timeline",save_id=fresh))
    assert [frame for frame,_ in baked_keys]==[0],baked_keys
    assert baked_keys!=before_keys
    assert images()==layered
    call("history_action",action="undo")
    undo_base_track=track(fresh)
    undo_base=call("get_timeline",save_id=fresh)
    undo_base_world=undo_base["world_pos"]
    assert persistent_keys(undo_base)==before_keys and undo_base["values"]==before_values
    assert document()==disabled_document and images()==disabled
    call("history_action",action="undo")
    restored=call("get_timeline",save_id=fresh)
    restored_track=track(fresh)
    restored_document=document()
    restored_state=call("get_app_state")
    assert persistent_keys(restored)==before_keys
    assert restored["values"]==before_values
    restored_images=images()
    if restored_images!=layered or restored_track!=layered_track or restored_document!=layered_document:
        print("animation layer undo mismatch",json.dumps({"layered_images":layered,"restored_images":restored_images,
            "layered_world":layered_world,"undo_base_world":undo_base_world,"restored_world":restored["world_pos"],
            "layered_track":layered_track,"undo_base_track":undo_base_track,"restored_track":restored_track,
            "restored_document":restored_document,"layered_document":layered_document,
            "restored_state":restored_state}),flush=True)
        print("animation layer explicit reevaluation",json.dumps({"x14":x_at(fresh,14),"images":images()}),flush=True)
    assert restored_track==layered_track and restored_document==layered_document,(restored_track,layered_track)
    assert restored_images==layered,(restored_images,layered)
    saved=call("project_action",action="save")
    assert json.loads(Path(saved["path"]).read_bytes())["format"]==43
    call("project_action",action="open",path=saved["path"])
    reopened_document=document()
    reopened_track=track(fresh)
    reopened_timeline=call("get_timeline",save_id=fresh)
    reopened_images=images()
    assert reopened_document==layered_document and reopened_track==layered_track,(reopened_document,layered_document)
    assert persistent_keys(reopened_timeline)==before_keys
    assert reopened_images==layered,(reopened_images,layered,reopened_timeline["world_pos"],call("get_app_state"))
    assert clip_file.read_bytes()==clip_bytes and bom_file.read_bytes()==bom_bytes
    print("native reusable animation layer clip file, source tempo, weighted repeats, exact baked render and history passed",flush=True)
    second=call("set_animation_layer",save_id=fresh,clip_id=imported_id,start_frame=14,weight=0.5,mask=1)["layer_id"]
    stack=track(fresh)
    assert [item["id"] for item in stack]==[repeat,second]
    assert abs(x_at(fresh,14)-9.75)<1e-6
    stack_images=images()
    initial_selection=call("get_app_state")["selected_save_ids"]
    call("set_animation_layer",save_id=fresh,clip_id=imported_id,layer_id=second,start_frame=14,order=0)
    reversed_stack=track(fresh)
    assert reversed_stack==stack[::-1]
    assert abs(x_at(fresh,14)-11)<1e-6
    reversed_images=images()
    assert all(reversed_images[mode]!=stack_images[mode] for mode in stack_images)
    call("history_action",action="undo")
    assert track(fresh)==stack and images()==stack_images
    call("history_action",action="redo")
    assert track(fresh)==reversed_stack and images()==reversed_images
    for bad in ([repeat,repeat],["missing"],[3],["missing",repeat]):
        call("set_animation_layer_active_set",save_id=fresh,layer_ids=bad,error=True)
        assert track(fresh)==reversed_stack
    muted=call("set_animation_layer_active_set",save_id=fresh,layer_ids=[repeat])
    assert muted=={"target":fresh,"layer_ids":[repeat],"changed":1}
    solo_stack=[dict(reversed_stack[0],enabled=False),reversed_stack[1]]
    assert track(fresh)==solo_stack and images()==layered
    call("project_action",action="save")
    assert not call("get_app_state")["project_changed"]
    assert call("set_animation_layer_active_set",save_id=fresh,layer_ids=[repeat])["changed"]==0
    assert not call("get_app_state")["project_changed"]
    call("history_action",action="undo")
    assert track(fresh)==reversed_stack and images()==reversed_images
    call("history_action",action="redo")
    assert track(fresh)==solo_stack and images()==layered
    assert call("set_animation_layer_active_set",save_id=fresh,layer_ids=[])["changed"]==1
    assert images()==disabled
    assert call("set_animation_layer_active_set",save_id=fresh,layer_ids=[repeat,second])["layer_ids"]==[second,repeat]
    assert track(fresh)==reversed_stack and images()==reversed_images
    assert persistent_keys(call("get_timeline",save_id=fresh))==before_keys
    assert call("get_app_state")["selected_save_ids"]==initial_selection
    call("set_animation_layer_active_set",save_id=fresh,layer_ids=[repeat])
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert track(fresh)==solo_stack and images()==layered
    assert persistent_keys(call("get_timeline",save_id=fresh))==before_keys
    print("native animation layer order and active set exact history and render passed",flush=True)
    call("project_action", action="new", name="layer-speed-endpoint", folder=tmp)
    call("set_playback", tempo=20, marker=0, playing=False)
    source = call("create_object", type="cube", name="speed-source")["save_id"]
    target = call("create_object", type="cube", name="speed-target")["save_id"]
    for frame, x in ((0, 11), (7, 21)):
        call("set_timeline_values", save_id=source, frame=frame,
             values={"POS_X": x, "TRANSITION": "linear"})
    call("set_timeline_values", save_id=target, values={"POS_X": 1})
    before_keys = persistent_keys(call("get_timeline", save_id=target))
    call("set_playback", marker=0, playing=False)
    clip = call("create_animation_layer_clip", save_id=source, name="fractional-speed", start_frame=0, end_frame=7)["clip_id"]
    call("set_playback", tempo=12, marker=0, playing=False)
    sentinel = call("create_object", type="cube", name="timeline-end-control")["save_id"]
    call("set_timeline_values", save_id=sentinel, frame=20, values={"POS_X": 5})
    call("set_playback", marker=0, playing=False)
    layer = call("set_animation_layer", save_id=target, clip_id=clip, start_frame=10, speed=2.1, mask=1)["layer_id"]
    def speed_positions():
        return [x_at(target, marker) for marker in (9,10,11,12,13,12,10)]
    assert persistent_keys(call("get_timeline", save_id=target)) == before_keys
    actual = speed_positions()
    expected = [1,11,16,21,1,21,11]
    assert all(abs(x-y)<1e-6 for x,y in zip(actual,expected)),actual
    saved=call("project_action",action="save")["path"]
    call("project_action",action="open",path=saved)
    assert all(abs(x-y)<1e-6 for x,y in zip(speed_positions(),expected))
    assert persistent_keys(call("get_timeline", save_id=target)) == before_keys
    print("native single-cycle speed preserves exact terminal frame and adjacent inactive markers",flush=True)
    call("project_action", action="new", name="layer-test-finished", folder=tmp)
print("native animation layers persistence, history and evaluation passed")
