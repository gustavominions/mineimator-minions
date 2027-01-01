import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser(description="native camera lens and framing regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", type=Path)
opts = parser.parse_args()
if opts.output_directory:
    opts.output_directory.mkdir(parents=True, exist_ok=True)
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


def render(camera, mode, frame, label=None):
    args = {"camera_save_id": camera, "renderer": mode, "frame": frame, "width": 192, "height": 128}
    if mode == "realistic":
        args["samples"] = 2
    result = call("render_camera_frame", raw=True, **args)
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", image[16:24]) == (192, 128)
    if label and opts.output_directory:
        (opts.output_directory/(label+"-"+mode+".png")).write_bytes(image)
    return hashlib.sha256(image).hexdigest()


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-camera-focus-") as tmp:
    call("project_action", action="new", name="camera-focus", folder=tmp)
    camera = call("create_object", type="camera", name="main camera",
                  values={"POS_X": -80, "POS_Y": 0, "POS_Z": 8,
                          "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 90, "CAM_FOV": 45})["save_id"]
    parent = call("create_object", type="folder", name="target parent",
                  values={"POS_X": 20, "POS_Y": 20, "POS_Z": 8})["save_id"]
    target = call("create_object", type="cube", name="focus target", parent_save_id=parent,
                  values={"RGB_MUL": "#ff4030"})["save_id"]
    near = call("create_object", type="cube", name="near subject",
                values={"POS_X": -36, "POS_Y": -16, "POS_Z": 8, "RGB_MUL": "#20dd80"})["save_id"]
    behind = call("create_object", type="cube", name="behind camera", values={"POS_X": -100})["save_id"]
    call("set_environment", ground_show=False, sky_clouds_show=False)
    args = {"camera_save_id": camera, "target_save_id": target}
    call("set_camera_focus_target", error=True, **args)
    effect = call("add_camera_effect", camera_save_id=camera, effect="dof",
                  values={"CAM_FX_DOF_DEPTH": 44, "CAM_FX_DOF_RANGE": 3,
                          "CAM_FX_DOF_FADE_SIZE": 4, "CAM_FX_DOF_BLUR_SIZE": 0.08})["effect_save_id"]
    call("set_timeline_values", save_id=effect, frame=10, values={"CAM_FX_DOF_DEPTH": 44})
    call("set_playback", marker=10, playing=False)
    call("select_timelines", save_ids=[near])
    target_timeline = call("get_timeline", save_id=target)
    assert target_timeline["world_pos"] == [20, 20, 8], target_timeline
    before = call("get_timeline", save_id=effect)
    camera_before = call("get_timeline", save_id=camera)
    modes = ("standard", "realistic")
    original = {mode: render(camera, mode, 10) for mode in modes}
    saved = call("project_action", action="save")
    assert saved["saved"]
    app = call("get_app_state")
    assert not app["project_changed"]
    reading = call("get_camera_focus_target", **args)
    assert reading["frame"] == 10 and reading["depth"] == 100 and abs(reading["optical_depth"] - 100) < 1e-9 and reading["previous_depth"] == 44, reading
    assert not reading["changed"] and call("get_app_state") == app
    for invalid in ({"target_save_id": behind}, {"target_save_id": effect},
                    {"target_save_id": camera}, {"camera_save_id": near}, {"target_save_id": 123}):
        call("set_camera_focus_target", error=True, **dict(args, **invalid))
        assert call("get_app_state") == app
        assert call("get_timeline", save_id=effect) == before
    actual = call("set_camera_focus_target", **args)
    assert actual["changed"] and actual["depth"] == 100
    after = call("get_timeline", save_id=effect)
    assert after["keyframe_count"] == before["keyframe_count"]
    for old, new in zip(before["keyframes"], after["keyframes"]):
        assert old["id"] == new["id"] and old["frame"] == new["frame"] and old["curve"] == new["curve"]
        expected = dict(old["values"])
        if old["frame"] == 10:
            expected["CAM_FX_DOF_DEPTH"] = 100
        assert new["values"] == expected, (old, new)
    assert call("get_timeline", save_id=camera) == camera_before
    state = call("get_app_state")
    assert state["selected_save_ids"] == app["selected_save_ids"] and state["timeline_marker"] == app["timeline_marker"] and state["project_changed"]
    focused = {mode: render(camera, mode, 10) for mode in modes}
    assert all(focused[mode] != original[mode] for mode in modes), (original, focused)
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert not call("set_camera_focus_target", **args)["changed"] and not call("get_app_state")["project_changed"]
    call("select_timelines", save_ids=[target])
    call("history_action", action="undo")
    assert call("get_camera_focus_target", **args)["previous_depth"] == 44
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("history_action", action="redo")
    assert call("get_camera_focus_target", **args)["previous_depth"] == 100
    assert {mode: render(camera, mode, 10) for mode in modes} == focused
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    call("set_playback", marker=10, playing=False)
    assert call("get_camera_focus_target", **args)["previous_depth"] == 100
    assert {mode: render(camera, mode, 10) for mode in modes} == focused
    call("set_timeline_values", save_id=effect, frame=10, values={"CAM_FX_DOF_DEPTH": 44})
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("set_timeline_values", save_id=effect, frame=10, values={"CAM_FX_DOF_DEPTH": 100})
    assert {mode: render(camera, mode, 10) for mode in modes} == focused
    call("set_playback", marker=9, playing=False)
    call("set_camera_focus_target", error=True, **args)
    call("set_playback", marker=10, playing=False)
    dof_args={"camera_save_id":camera,"frame":10}
    before=call("get_timeline",save_id=effect)
    read=call("configure_camera_dof",**dof_args)
    assert not read["changed"] and read["effect_save_id"]==effect and read["depth"]==100
    call("set_timeline_values",save_id=effect,frame=10,values={"CAM_FX_BLADE_AMOUNT":6})
    shaped={mode:render(camera,mode,10) for mode in modes}
    assert shaped["realistic"]!=focused["realistic"],(shaped,focused)
    settings={"depth":100,"range":7,"fade_size":8,"blur_size":0.09,"blur_ratio":0.3,"blades":6,"blade_angle":15,"blade_stretch":0.4}
    raw={"CAM_FX_DOF_DEPTH":100,"CAM_FX_DOF_RANGE":7,"CAM_FX_DOF_FADE_SIZE":8,
         "CAM_FX_DOF_BLUR_SIZE":0.09,"CAM_FX_DOF_BLUR_RATIO":0.3,"CAM_FX_BLADE_AMOUNT":6,
         "CAM_FX_BLADE_ANGLE":15,"CAM_FX_BLADE_STRETCH":0.4}
    call("set_timeline_values",save_id=effect,frame=10,values=raw)
    serial=call("get_timeline",save_id=effect)["keyframes"]
    serial_images={mode:render(camera,mode,10) for mode in modes}
    assert all(serial_images[mode]!=focused[mode] for mode in modes)
    call("history_action",action="undo")
    call("history_action",action="undo")
    def keys(rows,reopened=False):
        return [{k:v for k,v in row.items() if k!="selected" and (not reopened or k!="id")} for row in rows]
    assert keys(call("get_timeline",save_id=effect)["keyframes"])==keys(before["keyframes"])
    assert {mode:render(camera,mode,10) for mode in modes}==focused
    call("select_timelines",save_ids=[near])
    call("project_action",action="save")
    clean=call("get_app_state")
    initial=call("get_timeline",save_id=effect)
    for invalid in ({"blades":17},{"blades":3.5},{"blur_size":0.11},{"blur_ratio":-1.1},{"blade_stretch":2},
                    {"depth":-1},{"range":-1},{"fade_size":"8"},{"frame":9},{"camera_save_id":near},{"unknown":1}):
        call("configure_camera_dof",error=True,**dict(dof_args,**invalid))
        assert call("get_app_state")==clean and call("get_timeline",save_id=effect)==initial
    result=call("configure_camera_dof",**dict(dof_args,**settings))
    assert result["changed"] and all(result[k]==v for k,v in settings.items()),result
    assert keys(call("get_timeline",save_id=effect)["keyframes"])==keys(serial)
    assert {mode:render(camera,mode,10) for mode in modes}==serial_images
    assert call("get_app_state")["timeline_marker"]==clean["timeline_marker"]
    assert call("get_app_state")["selected_save_ids"]==clean["selected_save_ids"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert not call("configure_camera_dof",**dict(dof_args,**settings))["changed"] and call("get_app_state")==clean
    call("select_timelines",save_ids=[target])
    call("history_action",action="undo")
    assert keys(call("get_timeline",save_id=effect)["keyframes"])==keys(before["keyframes"])
    assert {mode:render(camera,mode,10) for mode in modes}==focused
    call("history_action",action="redo")
    assert keys(call("get_timeline",save_id=effect)["keyframes"])==keys(serial)
    assert {mode:render(camera,mode,10) for mode in modes}==serial_images
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert keys(call("get_timeline",save_id=effect)["keyframes"],True)==keys(serial,True)
    assert {mode:render(camera,mode,10) for mode in modes}==serial_images
    call("set_playback",marker=10,playing=False)
    print("native camera dof and bokeh shape match direct keys and exact renders, grouped history and persistence",flush=True)
    bloom_args={"camera_save_id":camera,"frame":10}
    call("configure_camera_bloom",error=True,**bloom_args)
    bloom=call("add_camera_effect",camera_save_id=camera,effect="bloom",
               values={"CAM_FX_BLOOM_INTENSITY":0})["effect_save_id"]
    call("set_timeline_values",save_id=bloom,frame=10,values={"CAM_FX_BLOOM_INTENSITY":0})
    call("set_playback",marker=10,playing=False)
    read=call("configure_camera_bloom",**bloom_args)
    assert read["effect_save_id"]==bloom and read["intensity"]==0 and not read["changed"],read
    initial_bloom=call("get_timeline",save_id=bloom)["keyframes"]
    unbloomed={mode:render(camera,mode,10) for mode in modes}
    bloom_settings={"radius":1.25,"intensity":2.5,"threshold":0.01,"transition":0.15,"ratio":0.4,"tint":"#80C0FF"}
    raw_bloom={"CAM_FX_BLOOM_RADIUS":1.25,"CAM_FX_BLOOM_INTENSITY":2.5,"CAM_FX_BLOOM_THRESHOLD":0.01,
               "CAM_FX_BLOOM_TRANSITION":0.15,"CAM_FX_BLOOM_RATIO":0.4,"CAM_FX_BLOOM_BLEND":"#80C0FF"}
    call("set_timeline_values",save_id=bloom,frame=10,values=raw_bloom)
    serial_bloom=call("get_timeline",save_id=bloom)["keyframes"]
    bloom_images={mode:render(camera,mode,10) for mode in modes}
    assert all(bloom_images[mode]!=unbloomed[mode] for mode in modes),(unbloomed,bloom_images)
    call("history_action",action="undo")
    assert keys(call("get_timeline",save_id=bloom)["keyframes"])==keys(initial_bloom)
    assert {mode:render(camera,mode,10) for mode in modes}==unbloomed
    call("select_timelines",save_ids=[near])
    call("project_action",action="save")
    clean=call("get_app_state")
    initial=call("get_timeline",save_id=bloom)
    for invalid in ({"radius":-1},{"intensity":"2"},{"threshold":-1},{"transition":-1},{"ratio":1.1},
                    {"tint":"#GG0000"},{"tint":"red"},{"tint":"#AA80C0FF"},{"frame":9},{"camera_save_id":near},{"unknown":1}):
        call("configure_camera_bloom",error=True,**dict(bloom_args,**invalid))
        assert call("get_app_state")==clean and call("get_timeline",save_id=bloom)==initial
    result=call("configure_camera_bloom",**dict(bloom_args,**bloom_settings))
    assert result["changed"] and all(result[k]==v for k,v in bloom_settings.items()),result
    assert keys(call("get_timeline",save_id=bloom)["keyframes"])==keys(serial_bloom)
    assert {mode:render(camera,mode,10) for mode in modes}==bloom_images
    assert call("get_app_state")["selected_save_ids"]==clean["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==clean["timeline_marker"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert not call("configure_camera_bloom",**dict(bloom_args,**bloom_settings))["changed"] and call("get_app_state")==clean
    call("select_timelines",save_ids=[target])
    call("history_action",action="undo")
    assert keys(call("get_timeline",save_id=bloom)["keyframes"])==keys(initial_bloom)
    assert {mode:render(camera,mode,10) for mode in modes}==unbloomed
    call("history_action",action="redo")
    assert keys(call("get_timeline",save_id=bloom)["keyframes"])==keys(serial_bloom)
    assert {mode:render(camera,mode,10) for mode in modes}==bloom_images
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert keys(call("get_timeline",save_id=bloom)["keyframes"],True)==keys(serial_bloom,True)
    assert {mode:render(camera,mode,10) for mode in modes}==bloom_images
    print("native camera bloom tint and intensity match direct keys, exact renders, grouped history and persistence",flush=True)
    grade_args={"camera_save_id":camera,"frame":10}
    call("configure_camera_grade",error=True,**grade_args)
    other=call("create_object",type="camera",name="ungraded camera",
               values={"POS_X":-80,"POS_Y":0,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":90,"CAM_FOV":45})["save_id"]
    grade=call("add_camera_effect",camera_save_id=camera,effect="color_correction")["effect_save_id"]
    neutral={"CAM_FX_CONTRAST":0,"CAM_FX_BRIGHTNESS":0,"CAM_FX_SATURATION":1,"CAM_FX_VIBRANCE":0,"CAM_FX_COLOR_BURN":"#FFFFFF"}
    call("set_timeline_values",save_id=grade,frame=0,values=neutral)
    call("set_timeline_values",save_id=grade,frame=10,values=neutral)
    call("set_playback",marker=10,playing=False)
    read=call("configure_camera_grade",**grade_args)
    assert read["effect_save_id"]==grade and read["saturation"]==1 and read["color_burn"]=="#FFFFFF"
    global_grade=call("get_color_grading")
    other_images={mode:render(other,mode,10) for mode in modes}
    initial_grade=call("get_timeline",save_id=grade)["keyframes"]
    def grade_images():
        return {(mode,frame):render(camera,mode,frame) for mode in modes for frame in (0,10)}
    baseline=grade_images()
    settings={"contrast":0.2,"brightness":-0.15,"saturation":0.4,"vibrance":0.3,"color_burn":"#FFE0C0"}
    raw_grade={"CAM_FX_CONTRAST":0.2,"CAM_FX_BRIGHTNESS":-0.15,"CAM_FX_SATURATION":0.4,
               "CAM_FX_VIBRANCE":0.3,"CAM_FX_COLOR_BURN":"#FFE0C0"}
    call("set_timeline_values",save_id=grade,frame=10,values=raw_grade)
    serial_grade=call("get_timeline",save_id=grade)["keyframes"]
    serial_images=grade_images()
    assert all(serial_images[mode,10]!=baseline[mode,10] and serial_images[mode,0]==baseline[mode,0] for mode in modes)
    call("history_action",action="undo")
    assert keys(call("get_timeline",save_id=grade)["keyframes"])==keys(initial_grade) and grade_images()==baseline
    call("select_timelines",save_ids=[near])
    call("project_action",action="save")
    state=call("get_app_state")
    for invalid in ({"contrast":-1},{"brightness":"1"},{"saturation":-1},{"vibrance":-1},{"color_burn":"red"},
                    {"frame":9},{"camera_save_id":other},{"unknown":1}):
        call("configure_camera_grade",error=True,**dict(grade_args,**invalid))
        assert call("get_app_state")==state and keys(call("get_timeline",save_id=grade)["keyframes"])==keys(initial_grade)
    result=call("configure_camera_grade",**dict(grade_args,**settings))
    assert result["changed"] and all(result[k]==v for k,v in settings.items()),result
    assert keys(call("get_timeline",save_id=grade)["keyframes"])==keys(serial_grade) and grade_images()==serial_images
    assert call("get_color_grading")==global_grade and {mode:render(other,mode,10) for mode in modes}==other_images
    assert call("get_app_state")["selected_save_ids"]==state["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==state["timeline_marker"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert not call("configure_camera_grade",**dict(grade_args,**settings))["changed"] and call("get_app_state")==clean
    call("select_timelines",save_ids=[target])
    call("history_action",action="undo")
    assert keys(call("get_timeline",save_id=grade)["keyframes"])==keys(initial_grade) and grade_images()==baseline
    call("history_action",action="redo")
    assert keys(call("get_timeline",save_id=grade)["keyframes"])==keys(serial_grade) and grade_images()==serial_images
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert keys(call("get_timeline",save_id=grade)["keyframes"],True)==keys(serial_grade,True) and grade_images()==serial_images
    assert call("get_color_grading")==global_grade and {mode:render(other,mode,10) for mode in modes}==other_images
    print("native camera local grade matches direct keys, exact isolated renders, grouped history and persistence",flush=True)
    precision_results=[]
    precision_ids=(camera,other,effect,bloom,grade,near,target)
    def precisions(reopened=False):
        return {sid:keys(call("get_timeline",save_id=sid)["keyframes"],reopened) for sid in precision_ids}
    def read_fields(tool):
        row=call(tool,camera_save_id=camera,frame=10)
        assert not row["changed"]
        return {k:v for k,v in row.items() if k not in ("camera_save_id","effect_save_id","frame","changed")}
    def capture(label):
        return {mode:render(camera,mode,10,label) for mode in modes}
    def isolate():
        call("set_playback",marker=10,playing=False)
        call("select_timelines",save_ids=[near])
    def settle(path,expected):
        previous=None
        stable=0
        for _ in range(12):
            result=call("project_action",action="save")
            assert result["saved"] and Path(result["path"]).resolve()==path.resolve()
            current=path.read_bytes()
            assert precisions()==expected
            stable=stable+1 if previous==current else 0
            if stable==2:
                return current
            previous=current
            time.sleep(.25)
        raise AssertionError("native effect baseline never reached stable exact save")
    cases=(
        ("dof",effect,"blur_size","CAM_FX_DOF_BLUR_SIZE",0.07654321,"depth","CAM_FX_DOF_DEPTH",44.23456789,
         {"blades":17},"#D06020"),
        ("bloom",bloom,"intensity","CAM_FX_BLOOM_INTENSITY",1.23456789,"threshold","CAM_FX_BLOOM_THRESHOLD",0.65432109,
         {"ratio":1.1},"#B05090"),
        ("grade",grade,"brightness","CAM_FX_BRIGHTNESS",-0.123456789,"saturation","CAM_FX_SATURATION",0.87654321,
         {"contrast":-1},"#7090C0"),
    )
    for kind,sid,field,channel,raw,changed_field,changed_channel,requested,invalid,sentinel_color in cases:
        tool="configure_camera_"+kind
        request={"camera_save_id":camera,"frame":10}
        call("set_timeline_values",save_id=sid,frame=10,values={channel:raw})
        isolate()
        assert read_fields(tool)[field]==raw,(kind,read_fields(tool))
        for locked in (camera,sid):
            assert call("set_timeline_flags",save_id=locked,lock=True)["lock"]
            locked_state=call("get_app_state")
            locked_rows=precisions()
            assert read_fields(tool)[field]==raw
            call(tool,error=True,**request,**{field:raw,changed_field:requested})
            assert call("get_app_state")==locked_state and precisions()==locked_rows
            assert not call("set_timeline_flags",save_id=locked,lock=False)["lock"]
        before_sentinel=precisions()
        call("set_timeline_values",save_id=near,frame=0,values={"RGB_MUL":sentinel_color})
        isolate()
        before=precisions()
        assert before!=before_sentinel and all(before[k]==before_sentinel[k] for k in before if k!=near)
        saved=call("project_action",action="save")
        assert saved["saved"]
        path=Path(saved["path"])
        source=settle(path,before)
        app=call("get_app_state")
        assert not app["project_changed"] and app["timeline_marker"]==10 and app["selected_save_ids"]==[near]
        original=capture(kind+"-raw-before")
        other_control={mode:render(other,mode,10) for mode in modes}
        assert call("get_app_state")==app and call("get_color_grading")==global_grade
        read=read_fields(tool)
        assert read[field]==raw and precisions()==before
        for bad in ({"unknown":1},invalid):
            call(tool,error=True,**request,**{field:raw,changed_field:requested},**bad)
            assert call("get_app_state")==app and precisions()==before and path.read_bytes()==source
        result=call(tool,**request,**read)
        after=precisions()
        current=call("get_app_state")
        identity_images=capture(kind+"-raw-reapply")
        actual=read_fields(tool)
        exact=not result["changed"] and after==before and actual==read and current==app
        allowed={k:[dict(row,values=dict(row["values"])) for row in rows] for k,rows in before.items()}
        next(row for row in allowed[sid] if row["frame"]==10)["values"][channel]=actual[field]
        assert after==allowed and all(actual[k]==read[k] for k in read if k!=field),(kind,actual,read)
        identity_pixels=identity_images==original
        assert {mode:render(other,mode,10) for mode in modes}==other_control and call("get_color_grading")==global_grade
        assert current["timeline_marker"]==app["timeline_marker"] and current["selected_save_ids"]==app["selected_save_ids"]
        assert path.read_bytes()==source
        saved=call("project_action",action="save")
        save_exact=saved["saved"] and path.read_bytes()==source
        call("history_action",action="undo")
        undone=precisions()
        history_exact=undone==before_sentinel
        if result["changed"]:
            assert undone==before,(kind,"identity mutation did not undo exactly")
            call("history_action",action="undo")
            assert precisions()==before_sentinel,(kind,"sentinel missing")
        else:
            assert history_exact,(kind,"no-op consumed history")
        call("history_action",action="redo")
        assert precisions()==before and read_fields(tool)[field]==raw
        isolate()
        assert capture(kind+"-raw-restored")==original
        positive=call(tool,**request,**{field:raw,changed_field:requested})
        rounded=float(f"{requested:.5f}")
        assert positive["changed"] and positive[changed_field]==rounded,positive
        mixed=precisions()
        expected={k:[dict(row,values=dict(row["values"])) for row in rows] for k,rows in before.items()}
        expected_key=next(row for row in expected[sid] if row["frame"]==10)
        expected_key["values"][changed_channel]=rounded
        mixed_exact=mixed==expected and positive[field]==raw
        expected_key["values"][channel]=positive[field]
        assert mixed==expected and all(positive[k]==read[k] for k in read if k not in (field,changed_field)),(kind,positive,read)
        changed_images=capture(kind+"-mixed")
        assert all(changed_images[mode]!=original[mode] for mode in modes),(kind,"genuine effect edit had no native visual response")
        assert {mode:render(other,mode,10) for mode in modes}==other_control and call("get_color_grading")==global_grade
        call("history_action",action="undo")
        assert precisions()==before and capture(kind+"-mixed-undo")==original
        call("history_action",action="redo")
        assert precisions()==mixed and capture(kind+"-mixed-redo")==changed_images
        canonical=float(f"{raw:.5f}")
        call("set_timeline_values",save_id=sid,frame=10,values={channel:canonical})
        isolate()
        persisted=precisions(True)
        disk_images=capture(kind+"-canonical")
        saved=call("project_action",action="save")
        assert saved["saved"]
        committed=path.read_bytes()
        doc=json.loads(committed)
        disk=next(row for row in doc["timelines"] if row["id"]==sid)["keyframes"]["10"]
        assert disk[channel]==canonical and disk[changed_channel]==rounded,(kind,disk)
        assert call("project_action",action="open",path=str(path))["loaded"]
        isolate()
        assert precisions(True)==persisted and read_fields(tool)[field]==canonical
        assert capture(kind+"-canonical-reopened")==disk_images and path.read_bytes()==committed
        assert {mode:render(other,mode,10) for mode in modes}==other_control and call("get_color_grading")==global_grade
        evidence={"kind":kind,"raw":raw,"reapplied":actual[field],"reported_changed":result["changed"],
                  "exact":exact,"pixels":identity_pixels,"history":history_exact,"save":save_exact,
                  "mixed_exact":mixed_exact,"real_change":True,"undo_redo":True,"disk_reopen":True}
        precision_results.append(evidence)
        print("native raw camera effect roundtrip "+json.dumps(evidence,sort_keys=True),flush=True)
    if opts.output_directory:
        (opts.output_directory/"camera-effect-roundtrip.json").write_text(json.dumps(precision_results,indent=2)+"\n",encoding="utf-8")

    shake = call("add_camera_effect", camera_save_id=camera, effect="shake")["effect_save_id"]
    call("set_playback", marker=10, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    app = call("get_app_state")
    before = call("get_timeline", save_id=effect)
    call("set_camera_focus_target", error=True, **args)
    assert call("get_app_state") == app and call("get_timeline", save_id=effect) == before

print("native camera optical focus, direct render parity, history and persistence passed", flush=True)
assert len(precision_results)==3 and all(all(row[key] for key in ("exact","pixels","history","save","mixed_exact")) for row in precision_results),"native camera effect read/apply changed raw authoring or history"
print("native camera effect raw read apply identity, mixed rounding, history, render and persistence exact",flush=True)
