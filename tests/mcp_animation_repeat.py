import argparse
import base64
import hashlib
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="batch keyframe regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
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
    if not error and not raw:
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



def image(camera, marker, renderer):
    args = {"camera_save_id": camera, "frame": marker, "renderer": renderer, "width": 192, "height": 128}
    if renderer == "realistic":
        args["samples"] = 2
    reply = call("render_camera_frame", raw=True, **args)
    png = base64.b64decode(reply["content"][1]["data"], validate=True)
    assert png.startswith(b"\x89PNG\r\n\x1a\n")
    return hashlib.sha256(png).hexdigest()


def saved():
    path = Path(call("project_action", action="save")["path"])
    return path, json.loads(path.read_text(encoding="utf-8"))


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-animation-repeat-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="repeat-test", folder=tmp)
    call("set_playback", tempo=30, playing=False)
    source = call("create_object", type="cube", name="clip-source")["save_id"]
    target = call("create_object", type="cube", name="layer-target",
                  values={"POS_X": 1, "POS_Z": 8, "RGB_MUL": "#ff4020"})["save_id"]
    other = call("create_object", type="cube", name="selection-control")["save_id"]
    camera = call("create_object", type="camera", name="cycle-camera",
                  values={"POS_X": 0, "POS_Y": -100, "POS_Z": 8,
                          "ROT_X": 0, "ROT_Y": 0, "ROT_Z": 0, "CAM_FOV": 45})["save_id"]
    call("set_environment", ground_show=False, sky_clouds_show=False)
    for frame, x in ((0, 11), (10, 21)):
        call("set_timeline_values", save_id=source, frame=frame, values={"POS_X": x, "TRANSITION": "linear"})
    clip = call("create_animation_layer_clip", save_id=source, name="cycle", start_frame=0, end_frame=10)["clip_id"]
    still = call("create_animation_layer_clip", save_id=source, name="single key", start_frame=0, end_frame=0)["clip_id"]
    call("set_timeline_flags", save_id=source, hide=True)
    call("set_timeline_flags", save_id=other, hide=True)
    call("set_playback", tempo=60, marker=0, playing=False)
    base = call("get_timeline", save_id=target)
    call("select_timelines", save_ids=[other])
    selected = call("get_app_state")["selected_save_ids"]
    args = {"save_id": target, "clip_id": clip, "start_frame": 4, "weight": .5, "mask": 7}
    first = call("set_animation_layer", **args)
    layer = first["layer_id"]
    args["layer_id"] = layer
    assert first["cycles"] == 1 and first["changed"]
    path, legacy = saved()
    assert legacy["format"] == 39 and legacy["animation_layers"]["version"] == 1
    assert "cycles" not in track(target)[0]
    assert call("get_app_state")["timeline_length"] == 24
    before = document()
    state = call("get_app_state")
    for invalid in ({"cycles": 0}, {"cycles": 257}, {"cycles": 1.5}, {"cycles": "3"},
                    {"cycles": 3, "clip_id": still}, {"cycles": 3, "speed": 0.000001}):
        call("set_animation_layer", error=True, **dict(args, **invalid))
        assert document() == before and call("get_app_state") == state
    assert not call("set_animation_layer", **args)["changed"]
    assert call("get_app_state") == state
    result = call("set_animation_layer", cycles=3, **args)
    assert result["changed"] and result["cycles"] == 3 and result["layer_id"] == layer
    assert call("get_app_state")["timeline_length"] == 64
    assert call("get_app_state")["selected_save_ids"] == selected
    call("set_timeline_values", save_id=other, frame=70, values={"POS_X": 1})
    expected = [(0,0), (4,5), (14,7.5), (24,5), (34,7.5), (44,5), (54,7.5), (64,10), (65,0)]
    for marker, delta in expected:
        assert abs(x_at(target, marker) - (base["world_pos"][0]+delta)) < 1e-7, (marker,delta)
        assert call("get_timeline", save_id=target)["keyframes"] == base["keyframes"]
    modes = ("standard","realistic")
    references = {renderer: [image(camera, f, renderer) for f in (4,14,64,65)] for renderer in modes}
    for renderer in modes:
        a,b,c,d = references[renderer]
        assert len({a,b,c,d}) == 4, (renderer,references)
        assert [image(camera, f, renderer) for f in (24,34,44,54,64)] == [a,b,a,b,c]
    # Changing the same layer to one cycle and undoing must not depend on selection.
    call("set_playback", marker=44, playing=False)
    call("select_timelines", save_ids=[source])
    assert call("set_animation_layer", cycles=1, **args)["changed"]
    assert x_at(target, 44) == base["world_pos"][0]
    call("select_timelines", save_ids=[other])
    call("history_action", action="undo")
    assert track(target)[0]["cycles"] == 3 and abs(x_at(target,44)-6) < 1e-7
    call("history_action", action="redo")
    assert "cycles" not in track(target)[0] and x_at(target,44) == base["world_pos"][0]
    call("history_action", action="undo")
    assert track(target)[0]["cycles"] == 3
    repeated = document()
    path, current = saved()
    assert current["format"] == 43 and current["animation_layers"]["version"] == 2
    assert current["animation_layers"]["tracks"][0]["layers"][0]["cycles"] == 3
    assert not call("set_animation_layer", cycles=3, **args)["changed"]
    assert not call("get_app_state")["project_changed"]
    call("project_action", action="open", path=str(path))
    assert document() == repeated
    for marker, delta in expected:
        assert abs(x_at(target, marker) - (base["world_pos"][0]+delta)) < 1e-7
    for renderer in modes:
        assert [image(camera,f,renderer) for f in (4,14,64,65)] == references[renderer]
    # Format43 supports previous independently optional features, including disk42.
    disk = call("create_object", type="area_light", name="disk")["save_id"]
    call("set_area_light_shape", save_id=disk, shape="disk")
    character = call("create_object", type="character", name="pose model")["save_id"]
    pose = call("pose_library", action="capture", save_id=character, name="pose")
    curve = call("create_object", type="cube", name="curve")["save_id"]
    call("add_keyframe", save_id=curve, frame=0, values={"POS_X":0})
    call("add_keyframe", save_id=curve, frame=10, values={"POS_X":10})
    call("set_keyframe_channel_curve", save_id=curve, frame=0, channel="POS_X", ease_in=[.2,.8], ease_out=[.7,.1])
    path, combined = saved()
    assert combined["format"] == 43 and combined["pose_library"]["poses"] == [pose]
    assert next(t for t in combined["timelines"] if t["id"]==disk)["area_disk"] is True
    encoded = next(t for t in combined["timelines"] if t["id"]==curve)["keyframes"]["0"]["CHANNEL_CURVES"]
    assert json.loads(encoded)["POS_X"] == [[.2,.8],[.7,.1]]
    call("project_action", action="open", path=str(path))
    assert call("get_timeline", save_id=disk)["area_light_shape"] == "disk"
    assert call("pose_library", action="get", pose_id=pose["id"]) == pose and document() == repeated
    assert abs(x_at(target,44)-6) < 1e-7
    for label, edit in (("downgraded", lambda d: d.update(format=42)),
                        ("absent", lambda d: d.pop("animation_layers")),
                        ("fake", lambda d: d["animation_layers"]["tracks"][0]["layers"][0].update(cycles=1))):
        invalid = json.loads(json.dumps(combined))
        edit(invalid)
        bad = root/(label+".miproject")
        bad.write_text(json.dumps(invalid),encoding="utf-8")
        state = call("get_app_state")
        call("project_action", action="open", path=str(bad), error=True)
        assert call("get_app_state") == state and document() == repeated
    # Lower format selection automatically returns after removing the new feature.
    call("set_animation_layer", cycles=1, **args)
    _, lower = saved()
    assert lower["format"] == 42 and lower["animation_layers"] == legacy["animation_layers"]
    call("set_area_light_shape", save_id=disk, shape="rectangle")
    _, lower = saved()
    assert lower["format"] == 41 and lower["pose_library"] == combined["pose_library"]
    call("pose_library", action="delete", pose_id=pose["id"])
    _, lower = saved()
    assert lower["format"] == 40 and lower["animation_layers"] == legacy["animation_layers"]
    call("set_keyframe_channel_curve", save_id=curve, frame=0, channel="POS_X", clear=True)
    _, lower = saved()
    assert lower["format"] == 39 and lower["animation_layers"] == legacy["animation_layers"]
    call("remove_animation_layer", save_id=target, layer_id=layer)
    call("delete_animation_layer_clip", clip_id=clip)
    call("delete_animation_layer_clip", clip_id=still)
    path, lower = saved()
    assert lower["format"] == 38 and "animation_layers" not in lower
    call("project_action", action="open", path=str(path))
    assert document()["tracks"] == [] and document()["clips"] == []
print("native finite animation cycles, exact renders, history and formats 38-43 passed", flush=True)
