import argparse
import hashlib
import io
import json
from pathlib import Path
import struct
import shutil
import tempfile
import time
import urllib.request

from PIL import Image

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--baseline",action="store_true")
parser.add_argument("--reference",type=Path)
parser.add_argument("--report",required=True,type=Path)
opts = parser.parse_args()
assert opts.baseline != bool(opts.reference)
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return result if raw else json.loads(result["content"][0]["text"])

def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError("native scene not ready")


def source(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))

def write_scene(path, document):
    path.write_text(json.dumps(document,ensure_ascii=False,separators=(",",":")),encoding="utf-8")
    assert source(path)==document

def pixels(path):
    data=path.read_bytes()
    assert data[:8]==bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II",data[16:24])==(160,120),path
    with Image.open(io.BytesIO(data)) as im:
        return im.convert("RGBA").tobytes()

def changed(a,b):
    assert len(a)==len(b)==160*120*4
    return sum(a[i:i+4]!=b[i:i+4] for i in range(0,len(a),4))

def digest(a):
    return hashlib.sha256(a).hexdigest()

def export(path,camera,renderer,start,end):
    before=ready()
    args=dict(output_directory=str(path),camera_save_id=camera,renderer=renderer,
              width=160,height=120,fps=30,start_frame=start,end_frame=end,watermark=False)
    if renderer=="realistic":
        args["samples"]=2
    job=call("export_image_sequence",**args)
    assert job["started"] and job["total_frames"]==end-start,job
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        status=call("get_export_status",job_id=job["job_id"])
        if status["state"] not in ("starting","running"):
            break
        time.sleep(.1)
    else:
        raise AssertionError("native PNG sequence timeout")
    assert status["state"]=="succeeded" and status["frames_done"]==end-start,status
    after=ready()
    for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height","timeline_marker","project_tempo","selected_save_ids"):
        assert after[key]==before[key],(key,before[key],after[key])
    files=sorted(path.glob("frame_*.png"))
    assert len(files)==end-start and len(list(path.iterdir()))==end-start,files
    evidence=opts.report.parent/"emission-glow-png"/path.name
    evidence.mkdir(parents=True,exist_ok=False)
    for file in files:
        shutil.copyfile(file,evidence/file.name)
    return [pixels(p) for p in files]

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-emission-glow-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",folder=str(root/"project"),name="emission-glow")
    for renderer in ("standard","realistic"):
        call("set_render_settings",preset="performance.mirender",renderer=renderer)
    camera=call("create_object",type="camera",name="cinematic camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-180,24],target=[0,0,24])
    values=call("get_timeline",save_id=camera)["values"]
    call("set_timeline_values",save_id=camera,values={axis:round(values.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
    call("set_timeline_values",save_id=camera,values={"CAM_FOV":45})
    emitter=call("create_object",type="cube",name="red luminous cue",values={
        "POS_Z":24,"SCA_X":2,"SCA_Y":2,"SCA_Z":2,"RGB_MUL":"#FF2020","GLOW_COLOR":"#FF2020"})["save_id"]
    call("set_timeline_values",save_id=emitter,frame=0,values={"VISIBLE":True})
    for frame in (1,2):
        call("set_timeline_values",save_id=emitter,frame=frame,values={"VISIBLE":False})
    call("create_object",type="cube",name="static matte cue",values={
        "POS_X":-48,"POS_Z":24,"RGB_MUL":"#B0C0D0"})
    effect=call("add_camera_effect",camera_save_id=camera,effect="emission_glow",
                values={"CAM_FX_EMISSION_GLOW_INTENSITY":0.8})["effect_save_id"]
    def assign_effect(intensity):
        for frame in (0,1,2):
            call("set_timeline_values",save_id=effect,frame=frame,values={"CAM_FX_EMISSION_GLOW_INTENSITY":intensity})
        call("set_playback",marker=0,playing=False)
    def verify_effect(intensity):
        observed={}
        for frame in (0,1,2):
            call("set_playback",marker=frame,playing=False)
            row=call("get_timeline",save_id=effect)
            value=row["values"].get("CAM_FX_EMISSION_GLOW_INTENSITY",1)
            assert value==intensity,(frame,intensity,row)
            observed[frame]=value
        call("set_playback",marker=0,playing=False)
        return observed
    assign_effect(0.8)
    verify_effect(0.8)
    call("set_playback",marker=0,tempo=30,playing=False)
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#FFFFFF",
         sky_color="#101010",sky_time=0,twilight=False,ground_show=False,sky_clouds_show=False,
         fog_show=False,wind=False,wind_strength=0)
    call("select_timelines",save_ids=[])
    saved=call("project_action",action="save")
    assert saved["saved"],saved
    path=Path(saved["path"])
    document=source(path)
    rows={row["id"]:row for row in document["timelines"]}
    assert not rows[emitter].get("glow",False),rows[emitter]
    rows[emitter]["glow"]=True
    assert all(document["render"][renderer]["glow"] for renderer in ("standard","realistic")),document["render"]
    enabled=path.with_name("emission_glow_enabled.miproject")
    write_scene(enabled,document)

    def open_scene(path):
        assert call("project_action",action="open",path=str(path))["loaded"]
        ready()
        assert call("get_app_state")["project_tempo"]==30

    open_scene(enabled)
    check=call("project_action",action="save")
    assert check["saved"]
    enabled=Path(check["path"])
    source_on=source(enabled)
    assert {row["id"]:row for row in source_on["timelines"]}[emitter]["glow"] is True
    for frame,visible in ((0,True),(1,False),(2,False)):
        call("set_playback",marker=frame,playing=False)
        timeline=call("get_timeline",save_id=emitter)
        assert bool(timeline["values"].get("VISIBLE",True))==visible,(frame,timeline)
    call("set_playback",marker=0,playing=False)
    enabled_values=verify_effect(0.8)
    assign_effect(0)
    disabled_values=verify_effect(0)
    disabled=enabled.with_name("emission_glow_disabled.miproject")
    check=call("project_action",action="save")
    assert check["saved"]
    source_off=source(Path(check["path"]))
    write_scene(disabled,source_off)
    write_scene(enabled,source_on)
    original_hashes={p:digest(p.read_bytes()) for p in (enabled,disabled)}

    def open_checked(path,intensity):
        open_scene(path)
        assert verify_effect(intensity)==(enabled_values if intensity else disabled_values)

    report={}
    for renderer in ("standard","realistic"):
        open_checked(enabled,0.8)
        continuous=export(root/(renderer+"-continuous"),camera,renderer,0,3)
        isolated={}
        isolated_off={}
        for frame in (0,1,2):
            open_checked(enabled,0.8)
            isolated[frame]=export(root/(renderer+"-isolated-"+str(frame)),camera,renderer,frame,frame+1)[0]
            open_checked(disabled,0)
            isolated_off[frame]=export(root/(renderer+"-isolated-off-"+str(frame)),camera,renderer,frame,frame+1)[0]
        open_checked(disabled,0)
        no_effect=export(root/(renderer+"-effect-off"),camera,renderer,0,3)
        report[renderer]={"intensity_enabled":enabled_values,"intensity_disabled":disabled_values,
                          "continuous":[digest(x) for x in continuous],
                          "isolated":{k:digest(v) for k,v in isolated.items()},
                          "no_effect":[digest(x) for x in no_effect],
                          "isolated_off":{k:digest(v) for k,v in isolated_off.items()},
                          "continuous_vs_isolated":[changed(continuous[i],isolated[i]) for i in range(3)],
                          "off_continuous_vs_isolated":[changed(no_effect[i],isolated_off[i]) for i in range(3)],
                          "isolated_vs_effect_off":[changed(isolated[i],isolated_off[i]) for i in range(3)],
                          "continuous_vs_effect_off":[changed(continuous[i],no_effect[i]) for i in range(3)],
                          "effect_off_hidden_repeat":no_effect[1]==no_effect[2]}
    assert {p:digest(p.read_bytes()) for p in original_hashes}==original_hashes
    print("EMISSION_GLOW_STALE_ORACLE",json.dumps(report,sort_keys=True),flush=True)
    opts.report.write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
    reference=None if opts.baseline else json.loads(opts.reference.read_text(encoding="utf-8"))
    for renderer,result in report.items():
        assert result["effect_off_hidden_repeat"] and result["off_continuous_vs_isolated"]==[0,0,0],(renderer,result)
        assert result["isolated_vs_effect_off"][0]>64 and result["isolated_vs_effect_off"][1:]==[0,0],(renderer,result)
        assert result["continuous_vs_isolated"][0]==0,(renderer,result)
        if opts.baseline:
            assert max(result["continuous_vs_isolated"][1:])>64,(renderer,result)
        else:
            assert result["continuous_vs_isolated"]==[0,0,0],(renderer,result)
            observed=json.loads(json.dumps(result))
            expected=reference[renderer]
            for key in ("intensity_enabled","intensity_disabled","isolated","isolated_off","no_effect",
                        "isolated_vs_effect_off","off_continuous_vs_isolated","effect_off_hidden_repeat"):
                assert observed[key]==expected[key],(renderer,key,observed[key],expected[key])
            assert observed["continuous"]==[expected["isolated"][str(i)] for i in range(3)],(renderer,observed,expected)
            assert observed["continuous_vs_effect_off"]==expected["isolated_vs_effect_off"],(renderer,observed,expected)
    print("native emission glow stale buffer reproduced" if opts.baseline else "native emission glow uses only current visible sources, exact isolated and continuous renders",flush=True)
