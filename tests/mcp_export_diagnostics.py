import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="native export diagnostics regression for a disposable editor")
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


import struct
import time


def wait_editor_idle():
    deadline=time.monotonic()+30
    stable=None
    state=None
    while time.monotonic()<deadline:
        state=call("get_app_state")
        queue=state["render_queue"]
        if (state["assets_ready"] and state["window_state"]=="" and not state["placing"]
                and queue["editor_idle"] and not state["timeline_playing"]):
            current=(state["project_file"],state["timeline_marker"],state["project_tempo"],
                     state["project_changed"],tuple(state["selected_save_ids"]),state.get("active_camera_save_id"))
            if stable==current:
                return
            stable=current
        else:
            stable=None
        time.sleep(.1)
    raise AssertionError(("editor did not become stably idle",state))


def assert_progress(status):
    total, done = status["total_frames"], status["frames_done"]
    assert 0 <= done <= total
    p = status["progress"]
    assert p["frames_remaining"] == total-done
    assert p["frame_fraction"] == done/total
    assert p["render_iterations_done"].isdigit() and p["current_frame_iterations"].isdigit()
    assert int(p["render_iterations_done"]) >= done
    assert (p["last_frame_iterations"] is None) == (done == 0)
    assert status["terminal"] == (status["state"] in ("succeeded","failed","cancelled"))
    if status["terminal"]:
        assert not status["cancel_available"]
    return p


def wait_job(job_id, expected_plan, terminal):
    deadline=time.monotonic()+120
    previous_frames=previous_iterations=0
    while time.monotonic() < deadline:
        status=call("get_export_status",job_id=job_id)
        p=assert_progress(status)
        assert status["plan"] == expected_plan
        assert status["frames_done"] >= previous_frames
        assert int(p["render_iterations_done"]) >= previous_iterations
        previous_frames=status["frames_done"]
        previous_iterations=int(p["render_iterations_done"])
        if status["terminal"]:
            assert status["state"]==terminal,status
            return status
        assert status["cancel_available"]
        time.sleep(.1)
    raise AssertionError(("export did not finish",job_id))


def assert_quick_complete(status, total):
    p=assert_progress(status)
    assert status["success"] and status["frames_done"]==status["total_frames"]==total
    assert p["render_iterations_done"]==str(total) and p["last_frame_iterations"]=="1"
    assert p["current_frame_iterations"]=="0" and p["frame_fraction"]==1


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-export-diagnostics-") as temp:
    root=Path(temp)
    call("project_action",action="new",name="export-diagnostics",folder=temp)
    cam=call("create_object",type="camera",name="shot",values={"POS_X":0,"POS_Y":-100,"POS_Z":32},look_at=[0,0,8])["save_id"]
    call("create_object",type="cube",name="subject")
    call("set_playback",tempo=24,marker=0,playing=False)
    call("project_action",action="save")
    wait_editor_idle()
    start=call("export_image_sequence",camera_save_id=cam,output_directory=str(root/"frames"),
               start_frame=2,end_frame=5,fps=24,width=64,height=66,renderer="quick",
               remove_background=True,watermark=False)
    job=start["job_id"]
    expected={"start_frame":2,"end_frame":5,"project_tempo":24,"fps":24,"width":64,"height":66,
              "renderer":"quick","include_audio":False,"remove_background":True,"watermark":False,"png_compression":None}
    assert start["plan"]==expected and start["total_frames"]==3
    assert_progress(start)
    finished=wait_job(job,expected,"succeeded")
    assert_quick_complete(finished,3)
    images=sorted((root/"frames").glob("frame_*.png"))
    assert len(images)==3
    for image in images:
        raw=image.read_bytes()
        assert raw[:8]==b"\x89PNG\r\n\x1a\n" and struct.unpack(">II",raw[16:24])==(64,66)
    call("set_playback",tempo=30,marker=3,playing=False)
    assert call("get_export_status",job_id=job)==finished
    assert call("get_app_state")["export"]==finished
    call("set_playback",tempo=24,marker=0,playing=False)
    wait_editor_idle()
    movie=call("export_video",camera_save_id=cam,output_path=str(root/"shot.mp4"),start_frame=0,
               end_frame=2,fps=24,width=65,height=65,renderer="quick",bitrate=1000000,
               include_audio=False,watermark=False)
    video_plan={"start_frame":0,"end_frame":2,"project_tempo":24,"fps":24,"width":66,"height":66,
                "renderer":"quick","bitrate":1000000,"include_audio":False,"remove_background":False,"watermark":False}
    assert movie["job_id"]!=job
    final_video=wait_job(movie["job_id"],video_plan,"succeeded")
    assert_quick_complete(final_video,2)
    assert (root/"shot.mp4").is_file() and (root/"shot.mp4").stat().st_size>0
    call("get_export_status",job_id=job,error=True)

    wait_editor_idle()
    quality=call("export_image_sequence",camera_save_id=cam,output_directory=str(root/"quality"),
                 start_frame=0,end_frame=1,fps=24,width=64,height=64,renderer="realistic",samples=3,png_compression=9)
    quality_plan={"start_frame":0,"end_frame":1,"project_tempo":24,"fps":24,"width":64,"height":64,
                  "renderer":"realistic","include_audio":False,"remove_background":False,"watermark":False,"png_compression":9}
    quality_final=wait_job(quality["job_id"],quality_plan,"succeeded")
    assert quality_final["samples_override"]==quality_final["completed_samples"]==quality_final["last_frame_samples"]==3
    qp=quality_final["progress"]
    assert qp["current_frame_iterations"]=="0" and qp["last_frame_iterations"]==qp["render_iterations_done"]
    assert int(qp["render_iterations_done"])>=1

    wait_editor_idle()
    cancelled=call("export_image_sequence",camera_save_id=cam,output_directory=str(root/"cancelled"),
                   start_frame=0,end_frame=1000,fps=24,width=64,height=64,renderer="quick",png_compression=0)
    cancel_plan={"start_frame":0,"end_frame":1000,"project_tempo":24,"fps":24,"width":64,"height":64,
                 "renderer":"quick","include_audio":False,"remove_background":False,"watermark":False,"png_compression":0}
    assert cancelled["plan"]==cancel_plan and cancelled["cancel_available"]
    request=call("cancel_export",job_id=cancelled["job_id"])
    assert request["cancel_requested"]
    terminal=wait_job(cancelled["job_id"],cancel_plan,"cancelled")
    assert not terminal["success"] and terminal["frames_done"] < terminal["total_frames"]
    assert len(list((root/"cancelled").glob("frame_*.png")))==terminal["frames_done"]
    assert terminal["progress"]["frames_remaining"] >0
    wait_editor_idle()
    call("set_playback",tempo=25,marker=0,playing=False)
    call("add_keyframe",save_id=cam,frame=10,values={"POS_X":10})
    wait_editor_idle()
    frame_range = root/"exact-range"
    exact_plan = dict(start_frame=0,end_frame=7,project_tempo=25,fps=25,width=64,height=66,
                      renderer="quick",include_audio=False,remove_background=True,watermark=False,png_compression=None)
    exact_start = call("export_image_sequence",camera_save_id=cam,output_directory=str(frame_range),
                       start_frame=0,end_frame=7,fps=25,width=64,height=66,renderer="quick",
                       remove_background=True,watermark=False)
    assert exact_start["total_frames"]==8,exact_start
    exact_final=wait_job(exact_start["job_id"],exact_plan,"succeeded")
    assert_quick_complete(exact_final,8)
    assert sorted(p.name for p in frame_range.glob("frame_*.png"))==[f"frame_{i}.png" for i in range(1,9)]
    print("native exact export baseline includes extra excluded-end PNG",flush=True)
print("native export diagnostics immutable plan, exact PNG/video frame and iteration counts, cancellation and job identity passed")
