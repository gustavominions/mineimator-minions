import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="batch keyframe regression test for a disposable editor")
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


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-animation-layers-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="layer-test", folder=tmp)
    call("set_playback", tempo=30, playing=False)
    source = call("create_object", type="cube", name="clip-source")["save_id"]
    target = call("create_object", type="cube", name="layer-target")["save_id"]
    other = call("create_object", type="cube", name="selection-control")["save_id"]
    for frame, x in ((0, 11), (10, 21)):
        call("set_timeline_values", save_id=source, frame=frame,
             values={"POS_X": x, "TRANSITION": "linear"})
    call("set_timeline_values", save_id=target, values={"POS_X": 1})
    call("set_playback", tempo=60, marker=0, playing=False)
    baseline = call("get_timeline", save_id=target)
    base_x = baseline["world_pos"][0]
    call("set_playback", tempo=30, marker=0, playing=False)
    call("select_timelines", save_ids=[other])
    selected = call("get_app_state")["selected_save_ids"]
    clip = call("create_animation_layer_clip", save_id=source, name="walk", start_frame=0, end_frame=10)["clip_id"]
    unused = call("create_animation_layer_clip", save_id=source, name="unused", start_frame=0, end_frame=10)["clip_id"]
    assert call("get_app_state")["selected_save_ids"] == selected
    call("set_playback", tempo=60, marker=0, playing=False)
    layer = call("set_animation_layer", save_id=target, clip_id=clip, start_frame=4, weight=0.5, mask=7)["layer_id"]
    assert call("get_app_state")["timeline_length"] == 24
    assert call("get_app_state")["selected_save_ids"] == selected
    call("set_timeline_values", save_id=other, frame=50, values={"POS_X": 5})
    for marker, delta in ((4, 5), (14, 7.5), (24, 10), (25, 0), (14, 7.5), (14, 7.5), (0, 0)):
        assert abs(x_at(target, marker) - (base_x + delta)) < 1e-6, marker
        assert call("get_timeline", save_id=target)["keyframes"] == baseline["keyframes"]

    call("set_playback", marker=14, playing=False)
    second = call("set_animation_layer", save_id=target, clip_id=clip, start_frame=14, weight=1, mask=7)["layer_id"]
    assert abs(x_at(target, 14) - (base_x + 10)) < 1e-6
    assert [item["id"] for item in track(target)] == [layer, second]
    call("history_action", action="undo")
    assert [item["id"] for item in track(target)] == [layer]
    assert abs(x_at(target, 14) - (base_x + 7.5)) < 1e-6
    call("history_action", action="redo")
    assert [item["id"] for item in track(target)] == [layer, second]
    assert abs(x_at(target, 14) - (base_x + 10)) < 1e-6

    call("set_animation_layer", save_id=target, clip_id=clip, layer_id=second, start_frame=14, enabled=False)
    assert abs(x_at(target, 14) - (base_x + 7.5)) < 1e-6
    call("remove_animation_layer", save_id=target, layer_id=second)
    assert [item["id"] for item in track(target)] == [layer]
    call("history_action", action="undo")
    assert [item["id"] for item in track(target)] == [layer, second]
    call("history_action", action="redo")
    assert [item["id"] for item in track(target)] == [layer]

    call("set_playback", marker=14, playing=False)
    call("select_timelines", save_ids=[other])
    selected_before_rename = call("get_app_state")["selected_save_ids"]
    before_rename = document()
    before_x = x_at(target, 14)
    call("project_action", action="save")
    assert not call("get_app_state")["project_changed"]
    for arguments in ({"clip_id": "missing", "new_name": "x"},
                      {"clip_id": clip, "new_name": "   "},
                      {"clip_id": clip, "new_name": "x" * 257},
                      {"clip_id": clip, "new_name": 123},
                      {"clip_id": 123, "new_name": "x"}):
        call("rename_animation_layer_clip", error=True, **arguments)
        assert document() == before_rename and not call("get_app_state")["project_changed"]
    renamed = call("rename_animation_layer_clip", clip_id=clip, new_name="  walk cycle  ")
    assert renamed == {"clip_id": clip, "name": "walk cycle", "changed": True}, renamed
    expected_rename = json.loads(json.dumps(before_rename))
    for item in expected_rename["clips"]:
        if item["id"] == clip:
            item["name"] = "walk cycle"
    assert document() == expected_rename
    assert [item["id"] for item in track(target)] == [layer] and x_at(target, 14) == before_x
    assert call("get_app_state")["selected_save_ids"] == selected_before_rename
    call("project_action", action="save")
    no_op = call("rename_animation_layer_clip", clip_id=clip, new_name=" walk cycle ")
    assert no_op == {"clip_id": clip, "name": "walk cycle", "changed": False}
    assert not call("get_app_state")["project_changed"] and document() == expected_rename
    call("select_timelines", save_ids=[source])
    call("history_action", action="undo")
    assert document() == before_rename and x_at(target, 14) == before_x
    call("select_timelines", save_ids=[other])
    call("history_action", action="redo")
    assert document() == expected_rename and x_at(target, 14) == before_x

    before = document()
    call("delete_animation_layer_clip", clip_id=clip, error=True)
    assert document() == before
    dup = call("duplicate_timeline", save_id=target)["save_id"]
    assert dup != target and track(dup) == track(target)
    call("history_action", action="undo")
    assert not track(dup)
    call("history_action", action="redo")
    assert track(dup) == track(target)
    call("delete_timeline", save_id=dup)
    assert not track(dup)
    call("history_action", action="undo")
    assert track(dup) == track(target)
    call("history_action", action="redo")
    assert not track(dup)

    expected = document()
    path = Path(call("project_action", action="save")["path"])
    saved = json.loads(path.read_text(encoding="utf-8"))
    assert saved["format"] == 39 and saved["animation_layers"]["version"] == 1
    call("project_action", action="open", path=str(path))
    assert document() == expected
    assert abs(x_at(target, 14) - (base_x + 7.5)) < 1e-6
    reopened = call("get_timeline", save_id=target)
    assert persistent_keys(reopened) == persistent_keys(baseline), (reopened["keyframes"], baseline["keyframes"])
    assert reopened["values"] == baseline["values"], (reopened["values"], baseline["values"])

    call("remove_animation_layer", save_id=target, layer_id=layer)
    call("delete_animation_layer_clip", clip_id=clip)
    call("delete_animation_layer_clip", clip_id=unused)
    assert document()["clips"] == [] and document()["tracks"] == []
    path = Path(call("project_action", action="save")["path"])
    saved38 = json.loads(path.read_text(encoding="utf-8"))
    assert saved38["format"] == 38 and "animation_layers" not in saved38
    call("project_action", action="open", path=str(path))
    assert document()["clips"] == [] and document()["tracks"] == []
    assert abs(x_at(target, 14) - base_x) < 1e-6

    # An ordinary inconsistent clip document must not replace the current scene.
    saved["animation_layers"]["clips"] = []
    bad = root / "missing-clip.miproject"
    bad.write_text(json.dumps(saved), encoding="utf-8")
    state = call("get_app_state")
    before_invalid = call("get_timeline", save_id=target)
    assert persistent_keys(before_invalid) == persistent_keys(baseline), (before_invalid["keyframes"], baseline["keyframes"])
    assert before_invalid["values"] == baseline["values"], (before_invalid["values"], baseline["values"])
    call("project_action", action="open", path=str(bad), error=True)
    assert call("get_app_state")["project_file"] == state["project_file"]
    assert document()["clips"] == [] and document()["tracks"] == []
    assert call("get_timeline", save_id=target) == before_invalid
    call("project_action", action="new", name="layer-test-finished", folder=tmp)
print("native animation layers persistence, history and evaluation passed")
