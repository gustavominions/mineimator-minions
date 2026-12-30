import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native camera lens and framing regression")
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
    args = {"camera_save_id": camera, "renderer": mode, "frame": frame, "width": 192, "height": 128}
    if mode == "realistic":
        args["samples"] = 2
    result = call("render_camera_frame", raw=True, **args)
    image = base64.b64decode(result["content"][1]["data"], validate=True)
    assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", image[16:24]) == (192, 128)
    return hashlib.sha256(image).hexdigest()


def lens(camera, frame=None, gate=24):
    args = {"camera_save_id": camera, "sensor_height_mm": gate}
    if frame is not None:
        args["frame"] = frame
    return call("get_camera_lens", **args)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-camera-lens-") as tmp:
    call("project_action", action="new", name="camera-lens", folder=tmp)
    camera = call("create_object", type="camera", name="main camera",
                  values={"POS_X": -80, "POS_Y": 0, "POS_Z": 8,
                          "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 90, "CAM_FOV": 45})["save_id"]
    other = call("create_object", type="camera", name="other camera",
                 values={"POS_X": -80, "POS_Y": 32, "POS_Z": 8,
                         "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 90, "CAM_FOV": 60})["save_id"]
    cube = call("create_object", type="cube", name="subject",
                values={"POS_Z": 8, "RGB_MUL": "#ff4030"})["save_id"]
    call("create_object", type="cube", name="framing subject",
         values={"POS_Y": 24, "POS_Z": 8, "RGB_MUL": "#20dd80"})
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_timeline_values", save_id=camera, frame=10, values={"CAM_FOV": 45})
    call("set_playback", marker=0, playing=False)
    call("select_timelines", save_ids=[other])
    before_camera = call("get_timeline", save_id=camera)
    before_other = call("get_timeline", save_id=other)
    before = lens(camera, 10)
    assert before["vertical_fov"] == 45 and before["frame"] == 10 and before["keyframe"]
    assert before["width"] > 0 and before["height"] > 0
    expected_horizontal = math.degrees(2 * math.atan(math.tan(math.radians(22.5)) * before["width"] / before["height"]))
    assert abs(before["horizontal_fov"] - expected_horizontal) < 1e-10
    assert abs(lens(camera, 10, 12)["focal_length_mm"] * 2 - before["focal_length_mm"]) < 1e-10
    modes = ("standard", "realistic")
    original = {mode: render(camera, mode, 0) for mode in modes}
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    saved = call("project_action", action="save")
    assert saved["saved"]
    app = call("get_app_state")
    assert not app["project_changed"]

    args = {"camera_save_id": camera, "frame": 10, "focal_length_mm": 35, "sensor_height_mm": 24}
    for invalid in ({"frame": 9}, {"focal_length_mm": 0}, {"focal_length_mm": 0.0001},
                    {"sensor_height_mm": 0}, {"sensor_height_mm": "24"}, {"camera_save_id": cube}):
        call("set_camera_lens", error=True, **dict(args, **invalid))
        assert call("get_app_state") == app
        assert call("get_timeline", save_id=camera) == before_camera
        assert call("get_timeline", save_id=other) == before_other
    call("get_camera_lens", camera_save_id=camera, frame=9, error=True)

    active = call("set_camera_lens", **args)
    assert active["changed"] and active["vertical_fov"] == 37.84929 and active["requested_focal_length_mm"] == 35
    assert abs(active["focal_length_mm"] - 35) < 1e-5
    assert lens(camera)["vertical_fov"] == 45
    assert lens(camera, 10)["vertical_fov"] == 37.84929
    assert call("get_timeline", save_id=other) == before_other
    state = call("get_app_state")
    assert state["selected_save_ids"] == app["selected_save_ids"] and state["timeline_marker"] == app["timeline_marker"]
    assert state["project_changed"]
    after_camera = call("get_timeline", save_id=camera)
    assert after_camera["keyframe_count"] == before_camera["keyframe_count"]
    for old, new in zip(before_camera["keyframes"], after_camera["keyframes"]):
        assert old["id"] == new["id"] and old["frame"] == new["frame"] and old["curve"] == new["curve"]
        expected = dict(old["values"])
        if old["frame"] == 10:
            expected["CAM_FOV"] = 37.84929
        assert new["values"] == expected, (old, new)
    shaded = {mode: render(camera, mode, 10) for mode in modes}
    assert all(shaded[mode] != original[mode] for mode in modes)
    assert {mode: render(camera, mode, 0) for mode in modes} == original
    saved = call("project_action", action="save")
    assert saved["saved"]
    assert not call("set_camera_lens", **args)["changed"] and not call("get_app_state")["project_changed"]
    call("select_timelines", save_ids=[cube])
    call("history_action", action="undo")
    assert lens(camera, 10)["vertical_fov"] == 45
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("select_timelines", save_ids=[other])
    call("history_action", action="redo")
    assert lens(camera, 10)["vertical_fov"] == 37.84929
    assert {mode: render(camera, mode, 10) for mode in modes} == shaded
    saved = call("project_action", action="save")
    call("project_action", action="open", path=saved["path"])
    assert lens(camera, 10)["vertical_fov"] == 37.84929
    assert lens(other, 0)["vertical_fov"] == 60
    assert {mode: render(camera, mode, 10) for mode in modes} == shaded
    assert {mode: render(camera, mode, 0) for mode in modes} == original
    call("set_timeline_values", save_id=camera, frame=10, values={"CAM_FOV": 45})
    assert {mode: render(camera, mode, 10) for mode in modes} == original
    call("set_timeline_values", save_id=camera, frame=10, values={"CAM_FOV": 37.84929})
    assert {mode: render(camera, mode, 10) for mode in modes} == shaded

    def lens_snapshot():
        return {sid:call("get_timeline",save_id=sid)["keyframes"] for sid in (camera,other)}
    def lens_renders():
        return {(sid,frame,mode):render(sid,mode,frame) for sid,frame in ((camera,0),(camera,10),(other,0)) for mode in modes}
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    initial=lens_snapshot()
    initial_images=lens_renders()
    group=[
        {"camera_save_id":camera,"frame":0,"focal_length_mm":24},
        {"camera_save_id":camera,"frame":10,"focal_length_mm":50},
        {"camera_save_id":other,"frame":0,"focal_length_mm":35,"sensor_height_mm":36},
    ]
    serial=[call("set_camera_lens",**row) for row in group]
    assert all(row["changed"] for row in serial)
    serial_keys=lens_snapshot()
    serial_images=lens_renders()
    assert all(serial_images[k]!=initial_images[k] for k in initial_images)
    for _ in group:
        call("history_action",action="undo")
    assert lens_snapshot()==initial and lens_renders()==initial_images
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    state=call("get_app_state")
    for bad in ([],group[:1]+[group[0]],group[:1]+[dict(group[1],frame=9)],
                group[:1]+[dict(group[1],focal_length_mm=0)],group[:1]+[dict(group[1],sensor_height_mm="24")],
                group[:1]+[dict(group[1],camera_save_id=cube)],group[:1]+[dict(group[1],extra=True)]):
        call("set_camera_lens_keys",targets=bad,error=True)
        assert call("get_app_state")==state and lens_snapshot()==initial
    result=call("set_camera_lens_keys",targets=group)
    assert result["changed"]==3 and result["undo_grouped"] and result["targets"]==serial
    assert lens_snapshot()==serial_keys and lens_renders()==serial_images
    assert call("get_app_state")["selected_save_ids"]==state["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==state["timeline_marker"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert call("set_camera_lens_keys",targets=group)["changed"]==0 and call("get_app_state")==clean
    call("select_timelines",save_ids=[other])
    call("history_action",action="undo")
    assert lens_snapshot()==initial and lens_renders()==initial_images
    call("history_action",action="redo")
    assert lens_snapshot()==serial_keys and lens_renders()==serial_images
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    def authored_keys(snapshot):
        return {sid:[{k:v for k,v in key.items() if k not in ("id","selected")} for key in keys]
                for sid,keys in snapshot.items()}
    reopened=lens_snapshot()
    assert authored_keys(reopened)==authored_keys(serial_keys),(reopened,serial_keys)
    reopened_images=lens_renders()
    assert reopened_images==serial_images,(reopened_images,serial_images)
    print("native camera lens key batch matches serial lenses, exact renders, one history action and persistence",flush=True)

    effect_a=call("add_camera_effect",camera_save_id=camera,effect="light_management")["effect_save_id"]
    effect_b=call("add_camera_effect",camera_save_id=other,effect="light_management")["effect_save_id"]
    for sid,frames in ((effect_a,(0,10)),(effect_b,(0,))):
        for frame in frames:
            call("set_timeline_values",save_id=sid,frame=frame,values={"CAM_FX_EXPOSURE":1})
    def exposure_keys(reopen=False):
        return {sid:[{k:v for k,v in key.items() if k!="selected" and (not reopen or k!="id")}
                     for key in call("get_timeline",save_id=sid)["keyframes"]] for sid in (effect_a,effect_b)}
    def exposure_images():
        return {(sid,frame,mode):render(sid,mode,frame) for sid,frame in ((camera,0),(camera,10),(other,0)) for mode in modes}
    targets=[{"camera_save_id":camera,"frame":0,"stops":-1},
             {"camera_save_id":camera,"frame":10,"stops":1},
             {"camera_save_id":other,"frame":0,"stops":0.5}]
    multipliers=[0.5,2,round(math.sqrt(2),5)]
    for target in targets:
        read=call("get_camera_exposure",camera_save_id=target["camera_save_id"],frame=target["frame"])
        assert read["multiplier"]==1 and read["stops"]==0
    call("select_timelines",save_ids=[cube])
    call("set_playback",marker=0,playing=False)
    call("project_action",action="save")
    initial=exposure_keys()
    initial_images=exposure_images()
    for target,value in zip(targets,multipliers):
        effect=effect_a if target["camera_save_id"]==camera else effect_b
        call("set_timeline_values",save_id=effect,frame=target["frame"],values={"CAM_FX_EXPOSURE":value})
    serial=exposure_keys()
    serial_images=exposure_images()
    assert all(serial_images[k]!=initial_images[k] for k in serial_images)
    for _ in targets:
        call("history_action",action="undo")
    assert exposure_keys()==initial and exposure_images()==initial_images
    call("select_timelines",save_ids=[cube])
    call("set_playback",marker=0,playing=False)
    call("project_action",action="save")
    state=call("get_app_state")
    for bad in ([],targets[:1]+[targets[0]],targets[:1]+[dict(targets[1],frame=9)],
                targets[:1]+[dict(targets[1],stops=9)],targets[:1]+[dict(targets[1],stops="1")],
                targets[:1]+[dict(targets[1],camera_save_id=cube)],targets[:1]+[dict(targets[1],extra=True)]):
        call("set_camera_exposure_keys",targets=bad,error=True)
        assert call("get_app_state")==state and exposure_keys()==initial
    result=call("set_camera_exposure_keys",targets=targets)
    assert result["changed"]==3 and result["undo_grouped"]
    assert [row["multiplier"] for row in result["targets"]]==multipliers
    for target,row in zip(targets,result["targets"]):
        actual=call("get_camera_exposure",camera_save_id=target["camera_save_id"],frame=target["frame"])
        assert actual=={k:v for k,v in row.items() if k not in ("changed","requested_stops")}
        assert abs(actual["stops"]-math.log2(actual["multiplier"]))<1e-12
    assert exposure_keys()==serial and exposure_images()==serial_images
    assert call("get_app_state")["selected_save_ids"]==state["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==state["timeline_marker"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert call("set_camera_exposure_keys",targets=targets)["changed"]==0 and call("get_app_state")==clean
    call("select_timelines",save_ids=[other])
    call("history_action",action="undo")
    assert exposure_keys()==initial and exposure_images()==initial_images
    call("history_action",action="redo")
    assert exposure_keys()==serial and exposure_images()==serial_images
    authored={sid:[{k:v for k,v in key.items() if k!="id"} for key in keys] for sid,keys in serial.items()}
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert exposure_keys(reopen=True)==authored and exposure_images()==serial_images
    print("native camera exposure stops match serial native multipliers, exact renders, grouped history and persistence",flush=True)

    frame_dir=Path(tmp)/"framing"
    frame_dir.mkdir()
    call("project_action",action="new",name="framing-projection",folder=str(frame_dir))
    cam=call("create_object",type="camera",name="projection camera",
             values={"POS_X":0,"POS_Y":0,"POS_Z":0,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":90})["save_id"]
    call("set_environment",ground_show=False,sky_clouds_show=False)
    def subject(name,pos,color=None):
        values=dict(zip(("POS_X","POS_Y","POS_Z"),pos))
        if color:
            values.update(RGB_MUL=color)
        return call("create_object",type="cube" if color else "controller",name=name,values=values)["save_id"]
    red=subject("lower left",(30,100,-20),"#ff0000")
    green=subject("upper right",(-30,100,20),"#00ff00")
    center=subject("center",(0,100,0))
    edge=subject("outside",(300,100,0))
    behind=subject("behind",(0,-20,0))
    near=subject("near",(0,0.5,0))
    far=subject("far",(0,10000000,0))
    targets=[red,green,center,edge,behind,near,far]
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[green])
    call("project_action",action="save")
    state=call("get_app_state")
    scene=[call("get_timeline",save_id=sid) for sid in [cam]+targets]
    def project(width=320,height=180):
        return call("get_camera_framing",camera_save_id=cam,target_save_ids=targets,width=width,height=height)
    result=project()
    rows=result["targets"]
    assert result["projection"]=="unshaken_perspective" and result["frame"]==0 and result["vertical_fov"]==90
    assert [r["save_id"] for r in rows]==targets
    assert [r["status"] for r in rows]==["in_frame","in_frame","in_frame","outside_frame","behind","near_clip","far_clip"],rows
    assert rows[4]["uv"] is None and rows[4]["optical_depth"]==-20
    assert rows[5]["optical_depth"]==0.5 and rows[6]["optical_depth"]>result["far_clip"]
    for row,expected in zip(rows[:3],[(0.5-30/200/(320/180),0.6),(0.5+30/200/(320/180),0.4),(0.5,0.5)]):
        assert all(abs(x-y)<1e-8 for x,y in zip(row["uv"],expected)),(row,expected)
        assert row["safe90"] and row["safe80"] and row["optical_depth"]==100
    square=project(128,128)
    assert abs(square["targets"][0]["uv"][0]-0.35)<1e-8 and square["targets"][0]["uv"][1]==rows[0]["uv"][1]
    default=call("get_camera_framing",camera_save_id=cam,target_save_ids=[red])
    assert default["width"]==lens(cam)["width"] and default["height"]==lens(cam)["height"]
    for bad in ({"target_save_ids":[red,red]}, {"target_save_ids":[cam]}, {"target_save_ids":["missing"]},
                {"target_save_ids":[]}, {"height":None}, {"width":63}, {"width":320.5}, {"frame":2}):
        call("get_camera_framing",error=True,**dict({"camera_save_id":cam,"target_save_ids":targets,"width":320,"height":180},**bad))
    assert call("get_app_state")==state and [call("get_timeline",save_id=sid) for sid in [cam]+targets]==scene

    def color_bounds():
        image=base64.b64decode(call("render_camera_frame",camera_save_id=cam,renderer="standard",
                                   frame=0,width=320,height=180,raw=True)["content"][1]["data"],validate=True)
        pos=8
        chunks=[]
        while pos+12<=len(image):
            n,kind=struct.unpack_from(">I4s",image,pos)
            data=image[pos+8:pos+8+n]
            if kind==b"IHDR":
                w,h,bits,color,comp,filt,interlace=struct.unpack(">IIBBBBB",data)
                assert (w,h,bits,comp,filt,interlace)==(320,180,8,0,0,0)
                channels={2:3,6:4}[color]
            elif kind==b"IDAT":
                chunks.append(data)
            elif kind==b"IEND":
                break
            pos+=12+n
        raw=zlib.decompress(b"".join(chunks))
        stride=w*channels
        assert len(raw)==h*(stride+1)
        prior=bytearray(stride)
        boxes=[[],[]]
        for y in range(h):
            i=y*(stride+1)
            filt,row=raw[i],bytearray(raw[i+1:i+1+stride])
            assert filt<=4
            for x in range(stride):
                l= row[x-channels] if x>=channels else 0
                u=prior[x]
                ul=prior[x-channels] if x>=channels else 0
                if filt==1: p=l
                elif filt==2: p=u
                elif filt==3: p=(l+u)//2
                elif filt==4:
                    v=l+u-ul
                    p=min((abs(v-l),0,l),(abs(v-u),1,u),(abs(v-ul),2,ul))[2]
                else: p=0
                row[x]=(row[x]+p)&255
            for x in range(w):
                r,g,b=row[x*channels:x*channels+3]
                if r>35 and r>1.7*max(g,b): boxes[0].append((x,y))
                if g>35 and g>1.7*max(r,b): boxes[1].append((x,y))
            prior=row
        assert all(len(box)>10 for box in boxes),[len(b) for b in boxes]
        return [(min(x for x,y in box),min(y for x,y in box),max(x for x,y in box),max(y for x,y in box)) for box in boxes]
    bounds=color_bounds()
    for row,box in zip(rows[:2],bounds):
        x,y=row["uv"][0]*320,row["uv"][1]*180
        assert box[0]-4<=x<=box[2]+4 and box[1]-4<=y<=box[3]+4,(row,box)
    print("native camera framing: pivot projection, clip and safe status, aspect override, exact read-only state and rendered color bounds passed",flush=True)
    fit_args={"camera_save_id":cam,"target_save_ids":[red,green,center],"width":320,"height":180,"fit_fraction":0.65}
    fit=call("get_camera_framing",**fit_args)["fit"]
    expected=2*math.degrees(math.atan(0.2/0.65))
    assert fit["status"]=="fit" and fit["current_fits"] and fit["blocking_save_ids"]==[]
    assert abs(fit["required_vertical_fov"]-expected)<1e-8 and expected<=fit["recommended_vertical_fov"]<expected+0.000011
    assert abs(fit["focal_length_mm"]-12/math.tan(math.radians(fit["recommended_vertical_fov"]/2)))<1e-10
    projected={row["save_id"]:row["uv"] for row in fit["targets"]}
    assert abs(projected[red][1]-0.825)<1e-6 and abs(projected[green][1]-0.175)<1e-6
    blocked=call("get_camera_framing",**dict(fit_args,target_save_ids=targets))["fit"]
    assert blocked["status"]=="clip_blocked" and blocked["blocking_save_ids"]==[behind,near,far]
    assert blocked["recommended_vertical_fov"] is None and blocked["focal_length_mm"] is None and not blocked["current_fits"]
    centered=call("get_camera_framing",**dict(fit_args,target_save_ids=[center]))["fit"]
    assert centered["status"]=="centered" and centered["current_fits"] and centered["focal_length_mm"] is None
    outside=call("get_camera_framing",**dict(fit_args,target_save_ids=[edge],width=128,height=128,fit_fraction=0.1))["fit"]
    assert outside["status"]=="outside_native_fov" and outside["required_vertical_fov"]>170 and not outside["current_fits"]
    square_fit=call("get_camera_framing",**dict(fit_args,width=128,height=128))["fit"]
    assert square_fit["recommended_vertical_fov"]>fit["recommended_vertical_fov"]
    for invalid in (-1,0.09,1.1,"0.8",True,None):
        call("get_camera_framing",error=True,**dict(fit_args,fit_fraction=invalid))
    assert call("get_app_state")==state and [call("get_timeline",save_id=sid) for sid in [cam]+targets]==scene
    untouched=call("get_timeline",save_id=cam)["keyframes"]
    fitted=call("set_camera_lens",camera_save_id=cam,frame=0,focal_length_mm=fit["focal_length_mm"])
    assert fitted["changed"] and fitted["vertical_fov"]==fit["recommended_vertical_fov"]
    actual=call("get_camera_framing",**fit_args)
    assert actual["fit"]["current_fits"] and actual["vertical_fov"]==fit["recommended_vertical_fov"]
    for row in actual["targets"]:
        assert all(abs(a-b)<1e-8 for a,b in zip(row["uv"],projected[row["save_id"]]))
    fitted_bounds=color_bounds()
    assert fitted_bounds!=bounds
    for row,box in zip(actual["targets"][:2],fitted_bounds):
        x,y=row["uv"][0]*320,row["uv"][1]*180
        assert box[0]-4<=x<=box[2]+4 and box[1]-4<=y<=box[3]+4,(row,box)
    call("history_action",action="undo")
    assert call("get_timeline",save_id=cam)["keyframes"]==untouched and color_bounds()==bounds
    print("native camera safe-frame lens fit matches analytic limit, predicted pivots and actual rendered color bounds",flush=True)
    catalog={row["id"]:row for row in call("get_video_templates")["presets"]}
    for name,size in {"portrait_720p":(720,1280),"portrait_1080p":(1080,1920),"square_1080p":(1080,1080),"scope_239":(2390,1000)}.items():
        assert (catalog[name]["width"],catalog[name]["height"])==size and catalog[name]["mcp_export_dimensions_supported"]
    assert catalog["uhd_4k_cinematic"]["width"]==5120 and not catalog["uhd_4k_cinematic"]["mcp_export_dimensions_supported"]
    call("set_timeline_values",save_id=cam,frame=0,values={"CAM_FOV":90})
    call("select_timelines",save_ids=[green])
    call("project_action",action="save")
    before=call("get_app_state")
    assert call("set_video_template",preset="portrait_720p")["changed"]
    state=call("get_app_state")
    assert (state["project_video_width"],state["project_video_height"])==(720,1280)
    assert state["selected_save_ids"]==before["selected_save_ids"] and state["timeline_marker"]==before["timeline_marker"]
    assert lens(cam,0)["width"]==720 and lens(cam,0)["height"]==1280
    call("project_action",action="save")
    clean=call("get_app_state")
    assert not call("set_video_template",preset="portrait_720p")["changed"] and call("get_app_state")==clean
    call("history_action",action="undo")
    assert (call("get_app_state")["project_video_width"],call("get_app_state")["project_video_height"])==(before["project_video_width"],before["project_video_height"])
    call("history_action",action="redo")
    assert lens(cam,0)["width"]==720 and lens(cam,0)["height"]==1280
    call("project_action",action="save")
    clean=call("get_app_state")
    before_key=call("get_timeline",save_id=cam)["keyframes"]
    for bad in ({"preset":"missing"},{"preset":"use_project"},{"preset":"scope_239","camera_save_id":cam},
                {"preset":"scope_239","camera_save_id":cam,"frame":3},
                {"preset":"scope_239","camera_save_id":red,"frame":0}):
        call("set_video_template",error=True,**bad)
        assert call("get_app_state")==clean and call("get_timeline",save_id=cam)["keyframes"]==before_key
    call("set_video_template",preset="scope_239",camera_save_id=cam,frame=0)
    reading=lens(cam,0)
    assert (reading["width"],reading["height"],reading["vertical_fov"])==(2390,1000,90)
    key=call("get_timeline",save_id=cam)["keyframes"]
    assert len(key)==len(before_key)==1 and key[0]["id"]==before_key[0]["id"] and key[0]["curve"]==before_key[0]["curve"]
    assert {k:v for k,v in key[0]["values"].items() if k not in ("CAM_SIZE_USE_PROJECT","CAM_WIDTH","CAM_HEIGHT")}=={k:v for k,v in before_key[0]["values"].items() if k not in ("CAM_SIZE_USE_PROJECT","CAM_WIDTH","CAM_HEIGHT")}
    state=call("get_app_state")
    assert state["selected_save_ids"]==clean["selected_save_ids"] and state["timeline_marker"]==clean["timeline_marker"]
    projected=call("get_camera_framing",camera_save_id=cam,target_save_ids=[red])
    assert (projected["width"],projected["height"])==(2390,1000) and abs(projected["targets"][0]["uv"][0]-(0.5-30/200/2.39))<1e-8
    actual=call("set_video_template",preset="use_project",camera_save_id=cam,frame=0)
    assert actual["changed"] and lens(cam,0)["width"]==720
    assert call("get_timeline",save_id=cam)["keyframes"][0]["values"]["CAM_WIDTH"]==2390
    call("history_action",action="undo")
    assert call("get_timeline",save_id=cam)["keyframes"]==key and lens(cam,0)["width"]==2390
    call("history_action",action="undo")
    assert call("get_timeline",save_id=cam)["keyframes"]==before_key and lens(cam,0)["width"]==720
    call("history_action",action="redo")
    assert call("get_timeline",save_id=cam)["keyframes"]==key
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert (lens(cam,0)["width"],lens(cam,0)["height"])==(2390,1000)
    assert (call("get_app_state")["project_video_width"],call("get_app_state")["project_video_height"])==(720,1280)
    assert call("get_camera_framing",camera_save_id=cam,target_save_ids=[red])==projected
    print("native portrait square and scope template catalog, project and camera history, exact framing and persistence passed",flush=True)
    call("set_timeline_values",save_id=cam,frame=10,values={"CAM_SIZE_USE_PROJECT":True})
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[green])
    call("project_action",action="save")
    state=call("get_app_state")
    scene=[call("get_timeline",save_id=sid) for sid in [cam]+targets]
    def preview_size(frame,width,height,scale,source):
        for mode in ("standard","realistic"):
            args={"camera_save_id":cam,"frame":frame,"renderer":mode,"samples":2}
            relative=call("render_camera_frame",raw=True,**args,camera_scale=scale)
            explicit=call("render_camera_frame",raw=True,**args,width=width,height=height)
            meta=json.loads(relative["content"][0]["text"])
            assert (meta["width"],meta["height"],meta["source_width"],meta["source_height"])==(width,height,*source),meta
            assert meta["camera_scale"]==scale
            png=base64.b64decode(relative["content"][1]["data"],validate=True)
            assert struct.unpack(">II",png[16:24])==(width,height)
            assert relative["content"][1]["data"]==explicit["content"][1]["data"]
            assert call("get_app_state")==state
    preview_size(0,478,200,0.2,(2390,1000))
    preview_size(10,180,320,0.25,(720,1280))
    for bad in ({"camera_scale":0.1},{"camera_scale":1.1},{"camera_scale":"0.25"},
                {"camera_scale":True},{"camera_scale":0.25,"width":180},{"camera_scale":0.25,"height":320}):
        call("render_camera_frame",error=True,camera_save_id=cam,frame=10,**bad)
        assert call("get_app_state")==state
    assert [call("get_timeline",save_id=sid) for sid in [cam]+targets]==scene
    print("native camera relative preview resolution follows evaluated portrait and scope keys with exact PNG and state parity",flush=True)


print("camera lens framing exact native FOV, history, keyframe isolation and project reload")
