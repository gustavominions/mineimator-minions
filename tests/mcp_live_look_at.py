import argparse
import base64
import hashlib
import struct
import json
from pathlib import Path
import math
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native live Look-at target controller regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--shear-output", type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, image=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    if image:
        png = base64.b64decode(result["content"][1]["data"],validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II",png[16:24]) == (192,128)
        return png
    return result if error else json.loads(result["content"][0]["text"])


def timelines():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def pos(sid):
    return call("get_timeline", save_id=sid)["world_pos"]


def near(a, b):
    assert max(abs(x-y) for x, y in zip(a, b)) < 1e-5, (a, b)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-live-look-at-") as tmp:
    call("project_action", action="new", name="live-look-at", folder=tmp)
    owner = call("create_object", type="controller", name="aim-controller")["save_id"]
    child = call("create_object", type="cube", name="aim-marker", parent_save_id=owner,
                 values={"POS_Y": 4})["save_id"]
    call("set_playback", marker=0, playing=False)
    near(pos(owner), [0, 0, 0])
    near(pos(child), [0, 4, 0])
    query = call("configure_look_at", save_id=owner)
    assert query["supported"] and query["modifier_save_id"] is None
    before = timelines()
    call("configure_look_at", save_id=owner, target_position=[1, 2], error=True)
    call("configure_look_at", save_id=owner, target_save_id=child, error=True)
    call("configure_look_at", save_id=owner, target_position=[1, 2, 3], target_save_id=child, error=True)
    call("configure_look_at", save_id=owner, target_position=[1, 2, 3], blend=2, error=True)
    assert timelines() == before

    result = call("configure_look_at", save_id=owner, target_position=[12, 0, 0],
                  target_name="animated-target", angular_offset=[0, 0, 0], blend=1, frame=0)
    target = result["created_target_save_id"]
    modifier = result["modifier_save_id"]
    assert target and modifier and result["target_save_id"] == target
    assert timelines()[target]["name"] == "animated-target" and "parent_save_id" not in timelines()[target]
    near(pos(target), [12, 0, 0])
    call("add_keyframe", save_id=target, frame=20, values={"POS_X": 0, "POS_Y": 12, "POS_Z": 0, "TRANSITION": "linear"})
    call("set_timeline_values", save_id=target, frame=0, values={"TRANSITION": "linear"})
    for frame, expected in ((0, [4, 0, 0]), (10, [math.sqrt(8), math.sqrt(8), 0]), (20, [0, 4, 0])):
        call("set_playback", marker=frame)
        near(pos(child), expected)
        query = call("configure_look_at", save_id=owner)
        assert query["target_save_id"] == target and query["modifier_save_id"] == modifier and query["blend"] == 1

    other = call("create_object", type="controller", name="other")["save_id"]
    call("configure_look_at", save_id=other, target_save_id=owner, frame=0)
    call("set_playback", marker=0)
    before = timelines()
    call("configure_look_at", save_id=owner, target_save_id=other, error=True)
    assert timelines() == before
    assert call("configure_look_at", save_id=owner)["target_save_id"] == target

    result = call("configure_look_at", save_id=owner, blend=0, frame=0)
    assert result["modifier_save_id"] == modifier and result["blend"] == 0
    assert len(call("list_modifiers", save_id=owner)["modifiers"]) == 1
    call("set_playback", marker=0)
    near(pos(child), [0, 4, 0])
    call("history_action", action="undo")
    call("set_playback", marker=0)
    near(pos(child), [4, 0, 0])
    assert call("configure_look_at", save_id=owner)["blend"] == 1

    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    document = json.loads(scene.read_bytes())
    stored = next(t for t in document["timelines"] if t["id"] == modifier)["keyframes"]["0"]
    assert stored["LOOK_AT_TARGET"] == target and stored.get("LOOK_AT_BLEND", 1) == 1
    assert call("project_action", action="open", path=str(scene))["loaded"]
    call("set_playback", marker=10)
    near(pos(child), [math.sqrt(8), math.sqrt(8), 0])
    assert call("configure_look_at", save_id=owner)["modifier_save_id"] == modifier
    print("live Look-at controller target, animated tracking, cycle rejection, native history and persistence passed")

with tempfile.TemporaryDirectory(prefix="minions-live-look-at-shear-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="look-at shear", folder=tmp)
    parent = call("create_object", type="controller", name="nonuniform parent",
                  values={"SCA_X": 2, "SCA_Y": 1, "SCA_Z": 1})["save_id"]
    owner = call("create_object", type="controller", name="rotated aim", parent_save_id=parent,
                 values={"ROT_Z": 45})["save_id"]
    x_marker = call("create_object", type="cube", name="x basis", parent_save_id=owner,
                    values={"POS_X": 24, "SCA_X": .25, "SCA_Y": .25, "SCA_Z": .25,
                            "RGB_MUL": "#E06040"})["save_id"]
    y_marker = call("create_object", type="cube", name="y basis", parent_save_id=owner,
                    values={"POS_Y": 24, "SCA_X": .25, "SCA_Y": .25, "SCA_Z": .25,
                            "RGB_MUL": "#4080E0"})["save_id"]
    camera = call("create_object", type="camera", name="shear camera",
                  values={"POS_X": 0, "POS_Y": -220, "POS_Z": 10,
                          "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 0, "CAM_FOV": 45})["save_id"]
    target = call("create_object", type="controller", name="aim target", values={"POS_X": 40})["save_id"]
    call("set_playback", marker=0, playing=False)
    seed = Path(call("project_action", action="save")["path"])
    saved = json.loads(seed.read_bytes())
    # Exercise the native disabled "resize" setting for normal inherited nonuniform scale.
    entry = next(row for row in saved["timelines"] if row["id"] == owner)
    entry["scale_resize"] = False
    edited = root/"no-resize.miproject"
    edited.write_text(json.dumps(saved),encoding="utf-8")
    assert call("project_action", action="open", path=str(edited))["loaded"]
    call("set_playback", marker=0, playing=False)

    def snapshot(label):
        positions = [pos(sid) for sid in (owner,x_marker,y_marker)]
        image = call("render_camera_frame", image=True, camera_save_id=camera, renderer="standard",
                     frame=0, width=192, height=128, samples=1)
        if opts.shear_output:
            opts.shear_output.mkdir(parents=True, exist_ok=True)
            (opts.shear_output/(label+".png")).write_bytes(image)
        return positions,image

    def same_pose(a,b):
        for x,y in zip(a[0],b[0]):
            near(x,y)

    before = snapshot("before")
    origin,x,y = before[0]
    e1 = [a-b for a,b in zip(x,origin)]
    e2 = [a-b for a,b in zip(y,origin)]
    dot = sum(a*b for a,b in zip(e1,e2))
    assert abs(dot)>100, ("fixture must exhibit native inherited nonorthogonal basis",before[0],dot)
    result = call("configure_look_at", save_id=owner, target_save_id=target,
                  angular_offset=[0,0,0], blend=1, frame=0)
    modifier = result["modifier_save_id"]
    assert modifier and result["blend"] == 1
    active = snapshot("active")
    assert max(abs(a-b) for x,y in zip(before[0],active[0]) for a,b in zip(x,y)) > 1, (before[0],active[0])
    radius=24*math.sqrt(2.5)
    near(active[0][0],[0,0,0])
    near(active[0][1],[0,-radius,0])
    near(active[0][2],[radius,0,0])

    result = call("configure_look_at", save_id=owner, blend=0, frame=0)
    assert result["modifier_save_id"] == modifier and result["blend"] == 0
    zero = snapshot("zero")
    assert call("history_action", action="undo")["ok"]
    assert call("configure_look_at", save_id=owner)["blend"] == 1
    undone = snapshot("undo")
    same_pose(undone,active)
    assert call("history_action", action="redo")["ok"]
    assert call("configure_look_at", save_id=owner)["blend"] == 0
    redone = snapshot("redo")
    same_pose(redone,zero)
    roundtrip = Path(call("project_action", action="save")["path"])
    authored = json.loads(roundtrip.read_bytes())
    entry = next(row for row in authored["timelines"] if row["id"] == owner)
    assert entry["scale_resize"] is False
    key = next(row for row in authored["timelines"] if row["id"] == modifier)["keyframes"]["0"]
    assert key["LOOK_AT_TARGET"] == target and key["LOOK_AT_BLEND"] == 0
    assert call("project_action", action="open", path=str(roundtrip))["loaded"]
    call("set_playback", marker=0, playing=False)
    reopened = snapshot("reopened")
    assert call("configure_look_at", save_id=owner)["blend"] == 0
    same_pose(reopened,zero)
    review = {label:{"positions": value[0], "png_sha256": hashlib.sha256(value[1]).hexdigest()}
              for label,value in (("before",before),("active",active),("zero",zero),
                                  ("undo",undone),("redo",redone),("reopened",reopened))}
    print("native look-at nonuniform basis",json.dumps({"dot":dot,"review":review}),flush=True)
    if opts.shear_output:
        (opts.shear_output/"review.json").write_text(json.dumps(review,indent=2),encoding="utf-8")
    same_pose(zero,before)
    same_pose(redone,before)
    same_pose(reopened,before)
    assert zero[1] == before[1] and redone[1] == before[1] and reopened[1] == before[1], "zero look-at altered native render pixels"
    assert undone[1] == active[1], "undo altered native active look-at render"
    print("native zero look-at preserves nonuniform inherited basis, history and persisted state",flush=True)

