import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native locked camera root focus inspection")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve() if opts.output_directory else None
if root is not None:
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
        if root is not None:
            (root/(label+"-"+mode+".png")).write_bytes(png)
        images[mode] = png
        print("native locked camera root focus image", label, mode, hashlib.sha256(png).hexdigest(), flush=True)
    return images


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-locked-camera-root-focus-") as tmp:
    call("project_action", action="new", name="locked-camera-root-focus", folder=tmp)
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
    def current():
        return call("get_app_state"),{sid:call("get_timeline",save_id=sid) for sid in ids},project.read_bytes()

    def check_denied(label, root_lock, effect_lock):
        state = snapshot(project)
        assert state[1][camera]["lock"] == root_lock and state[1][effect]["lock"] == effect_lock
        assert call("get_camera_focus_target",**args) == prior
        assert call("configure_camera_dof",**dof) == dof_read
        denied = call("configure_camera_dof",error=True,**dict(dof,depth=100))
        assert "Choose an unlocked effect keyframe" in denied["content"][0]["text"], denied
        denied = call("set_camera_focus_target",error=True,**args)
        assert "Choose an unlocked existing depth-of-field keyframe" in denied["content"][0]["text"], denied
        assert snapshot(project) == state
        assert render(camera,label) == original
        assert snapshot(project) == state
        print("native locked camera root focus denied",label,flush=True)
        return state

    call("set_timeline_flags",save_id=camera,lock=True)
    project = save()
    locked = check_denied("locked-root",True,False)
    call("history_action",action="undo")
    undone = current()
    assert not undone[1][camera]["lock"] and undone[1][effect] == locked[1][effect]
    assert undone[2] == locked[2] and dict(undone[0],project_changed=False) == locked[0]
    call("history_action",action="redo")
    redone = current()
    assert redone[1:] == locked[1:] and dict(redone[0],project_changed=False) == locked[0]
    project = save()
    call("project_action",action="open",path=str(project))
    project = save()
    check_denied("locked-root-reopened",True,False)

    call("set_timeline_flags",save_id=camera,lock=False)
    call("set_timeline_flags",save_id=effect,lock=True)
    project = save()
    check_denied("locked-effect",False,True)
    call("set_timeline_flags",save_id=effect,lock=False)
    project = save()
    unlocked = snapshot(project)
    assert not unlocked[1][camera]["lock"] and not unlocked[1][effect]["lock"]
    assert call("get_camera_focus_target",**args) == prior
    assert render(camera,"unlocked-positive-before") == original
    assert snapshot(project) == unlocked

    result = call("set_camera_focus_target",**args)
    assert result["changed"] and result["depth"] == 100 and result["previous_depth"] == 44, result
    changed = current()
    assert changed[0] == dict(unlocked[0],project_changed=True) and changed[2] == unlocked[2]
    assert all(changed[1][sid] == unlocked[1][sid] for sid in ids if sid != effect)
    assert not changed[1][camera]["lock"] and not changed[1][effect]["lock"]
    assert call("configure_camera_dof",**dof)["depth"] == 100
    old_keys = unlocked[1][effect]["keyframes"]
    new_keys = changed[1][effect]["keyframes"]
    assert len(old_keys) == len(new_keys)
    edits = 0
    for old,new in zip(old_keys,new_keys):
        expected = dict(old)
        if old["frame"] == 10:
            expected["values"] = dict(old["values"],CAM_FX_DOF_DEPTH=100)
            edits += 1
        assert new == expected,(old,new)
    assert edits == 1
    focused = render(camera,"unlocked-focused")
    assert all(focused[mode] != original[mode] for mode in focused)
    assert current() == changed

    call("history_action",action="undo")
    undone = current()
    assert undone[1:] == unlocked[1:] and dict(undone[0],project_changed=False) == unlocked[0]
    assert call("get_camera_focus_target",**args) == prior
    assert render(camera,"unlocked-focus-undone") == original
    call("history_action",action="redo")
    assert current() == changed
    assert render(camera,"unlocked-focus-redone") == focused

    project = save()
    assert project.read_bytes() != unlocked[2]
    call("project_action",action="open",path=str(project))
    project = save()
    reopened = snapshot(project)
    assert not reopened[1][camera]["lock"] and not reopened[1][effect]["lock"]
    assert call("configure_camera_dof",**dof)["depth"] == 100
    assert call("get_camera_focus_target",**args)["previous_depth"] == 100
    assert render(camera,"unlocked-focus-reopened") == focused
    assert snapshot(project) == reopened
    original_hashes = {"standard":"d8562dd6d8185b3ed9d3530f8c7e85bef39fb0eb278ba3a2b6f693e0674f8597",
                       "realistic":"055f536e6e1dcafd6294f266eeb2dee80ec2d6bbc0b2531545f7d0dc9cc823dd"}
    focused_hashes = {"standard":"e514376e18fe4372bf145c6a50d99da128cbf502573e7341ef7aedceb860d0b9",
                      "realistic":"2080ff64647a658591ac088d8778c8d09896270a13afb524585150aaa4d25b6f"}
    assert {mode:hashlib.sha256(png).hexdigest() for mode,png in original.items()} == original_hashes
    assert {mode:hashlib.sha256(png).hexdigest() for mode,png in focused.items()} == focused_hashes
    print("native locked camera root focus blocks edits and preserves read-only review",flush=True)
