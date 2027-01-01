import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="shot context regression test for a disposable editor")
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


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-shot-context-") as tmp:
    call("project_action", action="new", name="shot-context", folder=tmp)
    initial = call("get_shot_context")
    if initial["scene_counts"]["cameras"] == 0:
        assert initial["camera"] is None and initial["camera_source"] == "none"
        assert not initial["preview"]["dispatch_allowed"]
    cam_a = call("create_object", type="camera", name="shot a")["save_id"]
    cam_b = call("create_object", type="camera", name="shot b")["save_id"]
    point = call("create_object", type="point_light", name="key")["save_id"]
    spot = call("create_object", type="spot_light", name="rim")["save_id"]
    cube = call("create_object", type="cube", name="hero")["save_id"]
    for frame, fov in ((0,40),(12,55),(24,70)):
        call("add_keyframe", save_id=cam_a, frame=frame, values={"CAM_FOV":fov})
    call("set_playback", marker=12, playing=False)
    dirty = call("get_shot_context", camera_save_id=cam_a)
    assert not dirty["queue_preconditions"]["saved_project_present"]
    cue_start = call("timeline_markers", action="create", frame=2, name="in cue", color_index=0)["marker_save_id"]
    cue_end = call("timeline_markers", action="create", frame=17, name="out cue", color_index=0)["marker_save_id"]
    cue_equal = call("timeline_markers", action="create", frame=2, name="same frame", color_index=0)["marker_save_id"]
    saved_path = call("project_action", action="save")["path"]
    scene = call("list_timelines")["timelines"]
    before = call("get_app_state")
    cameras = [r for r in scene if r["type_id"] == next(x["type_id"] for x in scene if x["save_id"]==cam_a)]
    assert len(cameras) == initial["scene_counts"]["cameras"] + 2
    default = call("get_shot_context")
    active = before.get("active_camera_save_id")
    if active in [c["save_id"] for c in cameras]:
        assert default["camera_source"] == "active" and default["camera"]["save_id"] == active
    else:
        assert default["camera_source"] == "first_camera" and default["camera"]["save_id"] == cameras[0]["save_id"]
    assert default["scene_counts"] == {"cameras":len(cameras),
        "point_lights":initial["scene_counts"]["point_lights"]+1,
        "spot_lights":initial["scene_counts"]["spot_lights"]+1}
    result = call("get_shot_context", camera_save_id=cam_a, start_frame=2.25, end_frame=17.5, fps=24)
    assert result["camera_source"] == "explicit" and result["camera"]["save_id"] == cam_a
    keys = call("get_timeline", save_id=cam_a)["keyframes"]
    assert result["camera"]["keyframes"] == {"count":len(keys),"first_frame":min(k["frame"] for k in keys),
                                             "last_frame":max(k["frame"] for k in keys)}
    assert result["camera"]["keyframes"]["first_frame"]==0 and result["camera"]["keyframes"]["last_frame"]==24
    assert result["camera"]["local_lens"]["fov_degrees"] == 55
    assert result["timeline_marker"] == before["timeline_marker"] == 12
    assert result["project_tempo"] == before["project_tempo"]
    assert result["project_width"] == before["project_video_width"] and result["project_height"] == before["project_video_height"]
    assert result["preview"]["dispatch_allowed"] and result["queue_preconditions"]["saved_project_present"]
    v = result["video_range"]
    import math
    assert v["output_frames"] == math.ceil((17.5-2.25)/before["project_tempo"]*24)
    assert v["seconds"] == (17.5-2.25)/before["project_tempo"] and v["queue_range_valid"]
    assert not call("get_shot_context", end_frame=10000000, fps=240)["video_range"]["queue_range_valid"]
    assert result["range_source"] == "frames" and default["range_source"] == "full"
    assert result["timeline_region"] is None
    cues = call("get_shot_context", camera_save_id=cam_a, start_marker_save_id=cue_start, end_marker_save_id=cue_end, fps=24)
    assert cues["range_source"] == "markers"
    assert cues["cue_markers"] == {
        "start": {"marker_save_id": cue_start, "name": "in cue", "frame": 2},
        "end": {"marker_save_id": cue_end, "name": "out cue", "frame": 17},
    }
    cue_range = cues["video_range"]
    numeric = call("get_shot_context", camera_save_id=cam_a, start_frame=2, end_frame=17, fps=24)
    assert cue_range == numeric["video_range"] and cue_range["seconds"] == 15 / before["project_tempo"]
    for invalid in (
        {"start_marker_save_id": cue_start}, {"end_marker_save_id": cue_end},
        {"start_marker_save_id": cue_end, "end_marker_save_id": cue_start},
        {"start_marker_save_id": cue_start, "end_marker_save_id": cue_equal},
        {"start_marker_save_id": cube, "end_marker_save_id": cue_end},
        {"start_marker_save_id": cue_start, "end_marker_save_id": "missing"},
        {"start_marker_save_id": cue_start, "end_marker_save_id": cue_end, "start_frame": 2},
        {"start_marker_save_id": cue_start, "end_marker_save_id": cue_end, "use_timeline_region": True},
        {"use_timeline_region": True}, {"use_timeline_region": "yes"},
    ):
        call("get_shot_context", error=True, **invalid)
    for invalid in (
        {"camera_save_id":cube}, {"camera_save_id":"missing-camera-3125"}, {"camera_save_id":None},
        {"camera_save_id":""}, {"start_frame":-1}, {"start_frame":"1"}, {"end_frame":True},
        {"start_frame":4,"end_frame":4}, {"start_frame":4,"end_frame":3},
        {"fps":0}, {"fps":241}, {"fps":30.5}, {"fps":"30"}, {"arbitrary":1},
    ):
        call("get_shot_context", error=True, **invalid)
    assert call("get_app_state") == before and call("list_timelines")["timelines"] == scene

    # Real camera render and queue estimator use the same native resolution and frame-count paths.
    rendered = call("render_camera_frame", width=64, height=64, renderer="quick")
    assert rendered["camera_save_id"] == default["camera"]["save_id"] and rendered["bytes"]>0
    queue = call("render_queue_status")
    assert not queue["jobs"], "fixture requires an isolated fresh editor queue"
    job = {"camera_save_id":cam_a, "output_path":str(Path(tmp)/"test.mp4"),
           "width":64,"height":64,"renderer":"quick","start_frame":2.25,"end_frame":17.5,"fps":24}
    queued = call("render_queue_add", jobs=[job])
    assert queued["jobs"][0]["total_frames"] == v["output_frames"]
    assert not Path(job["output_path"]).exists()
    planned = call("get_shot_context", camera_save_id=cam_a, start_frame=2.25,end_frame=17.5,fps=24)
    assert planned["video_range"] == v and planned["queue_preconditions"]["remaining_slots"]==63
    call("render_queue_control", action="clear")
    assert not call("render_queue_status")["jobs"]
    assert not Path(job["output_path"]).exists()
    cue_job = dict(job, output_path=str(Path(tmp) / "cue.mp4"),
                   start_frame=cue_range["start_frame"], end_frame=cue_range["end_frame"])
    queued = call("render_queue_add", jobs=[cue_job])
    assert queued["jobs"][0]["total_frames"] == cue_range["output_frames"]
    call("render_queue_control", action="clear")
    assert not Path(cue_job["output_path"]).exists()

    document = json.loads(Path(saved_path).read_text(encoding="utf-8"))
    document["project"]["timeline"]["region_start"] = 3
    document["project"]["timeline"]["region_end"] = 18
    region_path = Path(tmp) / "region.miproject"
    region_path.write_text(json.dumps(document), encoding="utf-8")
    assert call("project_action", action="open", path=str(region_path))["loaded"]
    region_state = call("get_app_state")
    region_scene = call("list_timelines")["timelines"]
    selected = call("get_shot_context", use_timeline_region=True, fps=24)
    assert selected["range_source"] == "timeline_region"
    assert selected["timeline_region"] == {"start_frame": 3, "end_frame": 18}
    assert selected["video_range"] == call("get_shot_context", start_frame=3, end_frame=18, fps=24)["video_range"]
    full = call("get_shot_context")
    assert full["range_source"] == "full" and full["video_range"]["start_frame"] == 0
    assert full["video_range"]["end_frame"] == region_state["timeline_length"]
    assert full["timeline_region"] == selected["timeline_region"]
    call("get_shot_context", use_timeline_region=True, start_frame=3, error=True)
    assert call("get_app_state") == region_state and call("list_timelines")["timelines"] == region_scene
print("shot context camera selection, lens, native preview, queue estimate and read-only state passed")
print("native authored cue-pair and selected timeline range resolution verified")
