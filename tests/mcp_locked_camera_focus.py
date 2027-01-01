import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native locked camera focus inspection")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=False)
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
    assert bool(result.get("isError", False)) == error, (name,args,result)
    return result if raw or error else json.loads(result["content"][0]["text"])


def render(camera, label):
    images = {}
    for mode in ("standard","realistic"):
        args = {"camera_save_id": camera, "renderer": mode, "frame": 10, "width": 192, "height": 128}
        if mode == "realistic":
            args["samples"] = 2
        def image():
            result = call("render_camera_frame", raw=True, **args)
            png = base64.b64decode(result["content"][1]["data"], validate=True)
            assert png.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II", png[16:24]) == (192,128)
            return png
        png = image()
        assert image() == png, (label,mode)
        (root/(label+"-"+mode+".png")).write_bytes(png)
        images[mode] = png
        print("native locked camera focus image", label, mode, hashlib.sha256(png).hexdigest(), flush=True)
    return images


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-locked-camera-focus-") as tmp:
    call("project_action", action="new", name="locked-camera-focus", folder=tmp)
    camera = call("create_object", type="camera", name="main camera",
                  values={"POS_X":-80,"POS_Y":0,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":90,"CAM_FOV":45})["save_id"]
    parent = call("create_object", type="folder", name="target parent",
                  values={"POS_X":20,"POS_Y":20,"POS_Z":8})["save_id"]
    target = call("create_object", type="cube", name="focus target", parent_save_id=parent,
                  values={"RGB_MUL":"#ff4030"})["save_id"]
    near = call("create_object", type="cube", name="near subject",
                values={"POS_X":-36,"POS_Y":-16,"POS_Z":8,"RGB_MUL":"#20dd80"})["save_id"]
    behind = call("create_object", type="cube", name="behind camera", values={"POS_X":-100})["save_id"]
    call("set_environment", ground_show=False, sky_clouds_show=False)
    effect = call("add_camera_effect", camera_save_id=camera, effect="dof",
                  values={"CAM_FX_DOF_DEPTH":44,"CAM_FX_DOF_RANGE":3,
                          "CAM_FX_DOF_FADE_SIZE":4,"CAM_FX_DOF_BLUR_SIZE":0.08})["effect_save_id"]
    call("set_timeline_values", save_id=effect, frame=10, values={"CAM_FX_DOF_DEPTH":44})
    args = dict(camera_save_id=camera,target_save_id=target)
    dof = dict(camera_save_id=camera,frame=10)
    ids = (camera,parent,target,near,behind,effect)

    def save():
        call("set_playback",marker=10,playing=False)
        call("select_timelines",save_ids=[near])
        result = call("project_action",action="save")
        assert result["saved"], result
        return Path(result["path"])

    def snapshot(project):
        app = call("get_app_state")
        assert not app["project_changed"] and app["timeline_marker"] == 10 and app["selected_save_ids"] == [near]
        return app,{sid:call("get_timeline",save_id=sid) for sid in ids},project.read_bytes()

    project = save()
    state = snapshot(project)
    prior = call("get_camera_focus_target",**args)
    assert prior["frame"] == 10 and prior["depth"] == 100 and abs(prior["optical_depth"] - 100) < 1e-9 and prior["previous_depth"] == 44 and not prior["changed"], prior
    dof_read = call("configure_camera_dof",**dof)
    assert not dof_read["changed"] and dof_read["effect_save_id"] == effect and dof_read["depth"] == 44
    assert snapshot(project) == state
    original = render(camera,"unlocked")
    assert snapshot(project) == state
    call("set_timeline_flags",save_id=effect,lock=True)
    project = save()

    def check_locked(label):
        state = snapshot(project)
        assert state[1][effect]["lock"] and state[1][target]["world_pos"] == [20,20,8]
        assert call("configure_camera_dof",**dof) == dof_read
        reading = call("get_camera_focus_target",**args)
        assert reading == prior and call("get_camera_focus_target",**args) == reading, reading
        print("native locked focus read",label,json.dumps(reading,sort_keys=True),flush=True)
        denied = call("get_camera_focus_target",error=True,**dict(args,target_save_id=behind))
        assert "Target pivot must be in front of the camera and inside the render distance." in denied["content"][0]["text"], denied
        assert snapshot(project) == state
        denied = call("set_camera_focus_target",error=True,**args)
        assert "Choose an unlocked existing depth-of-field keyframe at the current marker." in denied["content"][0]["text"], denied
        call("configure_camera_dof",error=True,**dict(dof,depth=100))
        assert snapshot(project) == state
        assert render(camera,label) == original
        assert snapshot(project) == state

    check_locked("locked")
    call("project_action",action="open",path=str(project))
    project = save()
    check_locked("locked-reopened")
    call("set_timeline_flags",save_id=effect,lock=False)
    project = save()
    state = snapshot(project)
    assert not state[1][effect]["lock"]
    assert call("get_camera_focus_target",**args) == prior
    assert snapshot(project) == state
    result = call("set_camera_focus_target",**args)
    assert result["changed"] and result["depth"] == 100, result
    focused = render(camera,"focused")
    assert all(focused[mode] != original[mode] for mode in focused)
    call("history_action",action="undo")
    assert render(camera,"focus-undone") == original
    assert call("get_camera_focus_target",**args) == prior
    call("history_action",action="redo")
    assert render(camera,"focus-redone") == focused
    prior_hashes = {"standard":"d8562dd6d8185b3ed9d3530f8c7e85bef39fb0eb278ba3a2b6f693e0674f8597",
                    "realistic":"055f536e6e1dcafd6294f266eeb2dee80ec2d6bbc0b2531545f7d0dc9cc823dd"}
    focused_hashes = {"standard":"e514376e18fe4372bf145c6a50d99da128cbf502573e7341ef7aedceb860d0b9",
                      "realistic":"2080ff64647a658591ac088d8778c8d09896270a13afb524585150aaa4d25b6f"}
    assert {mode:hashlib.sha256(png).hexdigest() for mode,png in original.items()} == prior_hashes
    assert {mode:hashlib.sha256(png).hexdigest() for mode,png in focused.items()} == focused_hashes
    print("native locked camera focus reads the same optical depth and preserves exact baseline previews",flush=True)
