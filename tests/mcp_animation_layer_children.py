import argparse
import json
from pathlib import Path
import tempfile
import time
import urllib.request


parser = argparse.ArgumentParser(description="native child cube layer oracle for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    request = urllib.request.Request(url, data, headers={
        "Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=30) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result


def idle():
    offset = opts.trace.stat().st_size
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        with opts.trace.open("rb") as stream:
            stream.seek(offset)
            if b"ANIM_LAYER_ACTION_READY idle=1" in stream.read():
                return
        time.sleep(0.1)
    raise AssertionError("native animation layer editor idle predicate did not become true")


def create(name, kind="cube", parent="root"):
    return call("create_object", type=kind, name=name, parent_save_id=parent)["save_id"]


def pose(x, y, z, rotation, scale):
    return {"POS_X": x, "POS_Y": y, "POS_Z": z,
            "ROT_X": 0, "ROT_Y": 0, "ROT_Z": rotation,
            "SCA_X": scale, "SCA_Y": scale, "SCA_Z": scale}


def set_pose(target, values, frame=None):
    args = {"save_id": target, "values": {**values, "TRANSITION": "linear"}}
    if frame is not None:
        args["frame"] = frame
    call("set_timeline_values", **args)


def mix(a, b, p):
    return {channel: a[channel] + p * (b[channel] - a[channel]) for channel in a}


def sampled(base, first, last, marker):
    if not 4 <= marker <= 24:
        return base
    return mix(base, mix(first, last, (marker - 4) / 20), 0.5)


def timeline(target):
    return call("get_timeline", save_id=target)


def keys(target):
    return [(k["frame"], k["values"]) for k in timeline(target)["keyframes"]]


def layer_doc():
    return call("list_animation_layers", include_keys=True)


def track(target):
    return next((x for x in layer_doc()["tracks"] if x["target"] == target), None)


def compare(actual, reference, marker):
    a, b = timeline(actual)["world_pos"], timeline(reference)["world_pos"]
    assert a == b, (marker, actual, reference, a, b)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-child-layer-oracle-") as tmp:
    call("project_action", action="new", name="child-layer-oracle", folder=tmp)
    idle()
    call("set_playback", tempo=30, playing=False)
    parent_first, parent_last = pose(10, 2, 0, 30, 2), pose(20, 4, 0, 50, 3)
    child_first, child_last = pose(4, 1, 0, 20, 1.5), pose(8, 3, 0, 40, 2)
    parent_base, child_base = pose(1, 0, 0, 0, 1), pose(2, 0, 0, 0, 1)
    probe_pose = pose(3, 1, 0, 0, 1)
    source_parent = create("parent clip source")
    source_child = create("child clip source")
    set_pose(source_parent, parent_first, frame=0)
    set_pose(source_parent, parent_last, frame=10)
    set_pose(source_child, child_first, frame=0)
    set_pose(source_child, child_last, frame=10)
    idle()
    parent_clip = call("create_animation_layer_clip", save_id=source_parent, name="parent", start_frame=0, end_frame=10)["clip_id"]
    idle()
    child_clip = call("create_animation_layer_clip", save_id=source_child, name="child", start_frame=0, end_frame=10)["clip_id"]

    folder = create("shared transformed folder", "folder")
    set_pose(folder, pose(5, 0, 2, 10, 1.25))
    parent = create("layered parent", parent=folder)
    child = create("layered child", parent=parent)
    probe = create("layered descendant probe", parent=child)
    set_pose(parent, parent_base)
    set_pose(child, child_base)
    set_pose(probe, probe_pose)

    reference_parent = create("baked parent oracle", parent=folder)
    reference_child = create("baked child oracle", parent=reference_parent)
    reference_probe = create("baked descendant probe", parent=reference_child)
    set_pose(reference_probe, probe_pose)
    call("set_playback", tempo=60, playing=False)
    for frame in (0, 4, 14, 24, 25, 30):
        set_pose(reference_parent, sampled(parent_base, parent_first, parent_last, frame), frame=frame)
        set_pose(reference_child, sampled(child_base, child_first, child_last, frame), frame=frame)
    call("set_playback", marker=0, playing=False)
    pairings = ((parent, reference_parent), (child, reference_child), (probe, reference_probe))
    baseline = {target: keys(target) for target in (parent, child)}
    baseline_values = {target: timeline(target)["values"] for target in (parent, child)}
    idle()
    parent_layer = call("set_animation_layer", save_id=parent, clip_id=parent_clip,
                        start_frame=4, weight=0.5, mask=511)["layer_id"]
    idle()
    child_layer = call("set_animation_layer", save_id=child, clip_id=child_clip,
                       start_frame=4, weight=0.5, mask=511)["layer_id"]
    assert track(parent)["supported"] and track(child)["supported"]
    for marker in (0, 4, 14, 24, 25, 14, 14, 0, 24, 30):
        call("set_playback", marker=marker, playing=False)
        for actual, reference in pairings:
            compare(actual, reference, marker)
        for target in baseline:
            assert keys(target) == baseline[target] and timeline(target)["values"] == baseline_values[target], target

    call("set_playback", marker=14, playing=False)
    idle()
    call("set_animation_layer", save_id=child, clip_id=child_clip, layer_id=child_layer,
         start_frame=4, weight=1, mask=511)
    assert timeline(probe)["world_pos"] != timeline(reference_probe)["world_pos"]
    call("history_action", action="undo")
    compare(probe, reference_probe, 14)
    call("history_action", action="redo")
    assert timeline(probe)["world_pos"] != timeline(reference_probe)["world_pos"]
    call("history_action", action="undo")
    compare(probe, reference_probe, 14)

    sphere = create("unsupported sphere parent", "sphere")
    set_pose(sphere, pose(7, 2, 0, 15, 1))
    unsupported_control = create("unsupported base oracle", parent=sphere)
    set_pose(unsupported_control, child_base)
    call("set_timeline_parent", save_id=child, parent_save_id=sphere)
    call("set_playback", marker=14, playing=False)
    assert not track(child)["supported"] and track(child)["layers"][0]["id"] == child_layer
    compare(child, unsupported_control, 14)
    idle()
    call("set_animation_layer", save_id=unsupported_control, clip_id=child_clip,
         start_frame=4, weight=0.5, mask=511, error=True)
    assert track(unsupported_control) is None
    call("set_timeline_parent", save_id=child, parent_save_id=parent)
    call("set_playback", marker=14, playing=False)
    assert track(child)["supported"]
    for actual, reference in pairings:
        compare(actual, reference, 14)

    expected = layer_doc()
    saved = call("project_action", action="save")["path"]
    call("project_action", action="open", path=saved)
    idle()
    assert layer_doc() == expected
    for marker in (24, 14, 4, 0, 25, 30, 14):
        call("set_playback", marker=marker, playing=False)
        for actual, reference in pairings:
            compare(actual, reference, marker)
    assert keys(parent) == baseline[parent] and keys(child) == baseline[child]
    call("project_action", action="new", name="child-layer-oracle-finished", folder=tmp)
print("native cube/folder child layers match baked hierarchy positions and descendant transforms")
