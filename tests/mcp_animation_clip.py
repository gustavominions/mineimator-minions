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


def keys(timeline):
    data = call("get_timeline", save_id=timeline)
    return {item["frame"]: item["values"] for item in data["keyframes"]}


def find_objects(node, save_id):
    if isinstance(node, dict):
        if node.get("id") == save_id:
            yield node
        for value in node.values():
            yield from find_objects(value, save_id)
    elif isinstance(node, list):
        for value in node:
            yield from find_objects(value, save_id)



assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-animation-clip-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="clip-test", folder=tmp)
    call("set_playback", tempo=30, playing=False)
    source = call("create_object", type="cube", name="clip-source")["save_id"]
    target = call("create_object", type="cube", name="clip-target")["save_id"]
    native = call("create_object", type="cube", name="native-file-target")["save_id"]
    other = call("create_object", type="cube", name="selection-control")["save_id"]
    for frame, x, rot, ease in ((4, 10, 15, 0.2), (12, 20, 30, 0.3), (20, 40, 55, 0.4)):
        call("set_timeline_values", save_id=source, frame=frame,
             values={"POS_X": x, "ROT_Z": rot}, ease_in=[ease, 0.5], ease_out=[0.75, 0.8])
    call("select_timelines", save_ids=[other])
    before = call("get_app_state")
    before_source = keys(source)
    clip = root / "walk.miframes"
    saved = call("save_animation_clip", save_id=source, start_frame=4, end_frame=20, output_path=str(clip))
    assert saved["length"] == 16 and saved["tempo"] == 30 and saved["keyframes"] == 3, saved
    payload = clip.read_bytes()
    doc = json.loads(payload)
    assert doc["is_model"] is False and [k["position"] for k in doc["keyframes"]] == [0, 8, 16], doc
    assert call("get_app_state") == before and keys(source) == before_source
    call("save_animation_clip", save_id=source, start_frame=4, end_frame=20, output_path=str(clip), error=True)
    assert clip.read_bytes() == payload
    assert not list(root.glob(".clip-*"))

    call("set_playback", tempo=60, playing=False)
    # Existing native file opener, not the new MCP paste route.
    def authored(track):
        return [{k: v for k, v in row.items() if k not in ("id", "selected")}
                for row in call("get_timeline", save_id=track)["keyframes"]]
    def live_ids(track):
        return {row["id"] for row in call("get_timeline", save_id=track)["keyframes"]}
    call("set_timeline_values", save_id=other, frame=7, values={"POS_X": 123, "ROT_Z": 45})
    native_before = authored(native)
    native_before_ids = live_ids(native)
    native_before_animated = call("get_timeline", save_id=native)["animated"]
    other_before = authored(other)
    other_ids = live_ids(other)
    call("select_timelines", save_ids=[native])
    result = call("import_asset_to_scene", path=str(clip))
    assert result["ok"], result
    native_keys = keys(native)
    # Native insertion marker is controlled by the timeline UI.
    native_clip_frames = sorted(f for f,v in native_keys.items() if v.get("POS_X") in (10, 20, 40))
    assert len(native_clip_frames) == 3 and [f-native_clip_frames[0] for f in native_clip_frames] == [0,16,32], native_keys
    for actual, src in zip(native_clip_frames, (4,12,20)):
        for channel in ("POS_X", "ROT_Z", "TRANSITION", "EASE_IN_X", "EASE_OUT_Y"):
            assert native_keys[actual].get(channel) == before_source[src].get(channel), (actual, src, channel, native_keys[actual], before_source[src])

    print("native file clip initial import and remapping verified before history", flush=True)
    imported = authored(native)
    imported_ids = live_ids(native) - native_before_ids
    call("select_timelines", save_ids=[other])
    call("history_action", action="undo")
    assert authored(native) == native_before, "native clip import undo left imported keys"
    assert call("get_timeline", save_id=native)["animated"] == native_before_animated
    assert authored(other) == other_before and live_ids(other) == other_ids
    assert keys(source) == before_source
    call("select_timelines", save_ids=[other])
    call("history_action", action="redo")
    assert authored(native) == imported, ("native clip redo wrong destination or values", authored(native), imported)
    assert authored(other) == other_before and live_ids(other) == other_ids
    assert native_before_ids <= live_ids(native) and live_ids(native).isdisjoint(imported_ids)
    first_redo = live_ids(native) - native_before_ids
    call("select_timelines", save_ids=[])
    call("history_action", action="undo")
    assert authored(native) == native_before and authored(other) == other_before
    call("select_timelines", save_ids=[])
    call("history_action", action="redo")
    assert authored(native) == imported and native_before_ids <= live_ids(native) and live_ids(native).isdisjoint(first_redo)
    assert authored(other) == other_before and live_ids(other) == other_ids
    assert keys(source) == before_source and clip.read_bytes() == payload
    print("native file import undo and redo preserve destination, unrelated selection and exact clip curves")

    call("select_timelines", save_ids=[other])
    initial_target = keys(target)
    selected = call("get_app_state")["selected_save_ids"]
    result = call("apply_animation_clip", save_id=target, path=str(clip), frame=40)
    assert result["frames"] == [40,56,72] and result["undo_grouped"], result
    after = keys(target)
    for dest, src in zip((40,56,72), (4,12,20)):
        for channel in ("POS_X", "ROT_Z", "TRANSITION", "EASE_IN_X", "EASE_OUT_Y"):
            assert after[dest].get(channel) == before_source[src].get(channel), (dest, src, channel, after[dest], before_source[src])
    assert call("get_app_state")["selected_save_ids"] == selected
    assert keys(source) == before_source
    before_collision = call("get_app_state")
    call("apply_animation_clip", save_id=target, path=str(clip), frame=40, error=True)
    assert keys(target) == after and call("get_app_state") == before_collision
    clip.unlink()
    call("history_action", action="undo")
    assert keys(target) == initial_target
    call("history_action", action="redo")
    assert keys(target) == after, "redo depended on external clip file"
    saved_project = call("project_action", action="save")["path"]
    call("project_action", action="open", path=saved_project)
    assert keys(target) == after and keys(source) == before_source
    assert authored(native) == imported and authored(other) == other_before
print("native animation clip save, load, remap, undo/redo and persistence passed")
