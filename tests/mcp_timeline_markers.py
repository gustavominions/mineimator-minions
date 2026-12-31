import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native timeline cue marker regression")
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)["result"]
    assert result.get("isError", False) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def cues(**args):
    return call("timeline_markers", action="list", **args)


def cue(sid):
    return next(r for r in cues()["markers"] if r["marker_save_id"] == sid)


def edit(action, sid=None, **args):
    if sid is not None:
        args["marker_save_id"] = sid
    return call("timeline_markers", action=action, **args)


with tempfile.TemporaryDirectory(prefix="minions-cues-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="cue-regression", folder=str(root / "project"))
    camera = call("create_object", type="camera")["save_id"]
    call("add_keyframe", save_id=camera, frame=40)
    call("set_playback", tempo=20, marker=7)
    call("select_timelines", save_ids=[camera])
    original = call("project_action", action="save")["path"]
    assert cues()["markers"] == []
    palette = cues()["color_count"]
    assert palette >= 2
    state = call("get_app_state")
    for args in ({"frame": -1, "name": "bad"}, {"frame": 4.5, "name": "bad"},
                 {"frame": 3, "name": ""}, {"frame": 3, "name": "bad", "color_index": palette}):
        call("timeline_markers", action="create", error=True, **args)
    assert not call("get_app_state")["project_changed"] and cues()["markers"] == []
    first = edit("create", frame=10, name="dialogue start", color_index=0)
    a = first["marker_save_id"]
    second = edit("create", frame=5, name="camera cut", color_index=1)
    b = second["marker_save_id"]
    third = edit("create", frame=10, name="effect cue", color_index=1)
    c = third["marker_save_id"]
    assert len({a, b, c}) == 3
    assert [r["marker_save_id"] for r in cues()["markers"]] == [b, a, c]
    assert cue(a)["time_seconds"] == 0.5
    assert cues(offset=1, limit=1)["markers"] == [cue(a)]
    assert cues(offset=1, limit=1)["page"]["next_offset"] == 2
    assert cues(offset=3)["markers"] == []
    initial = cues()["markers"]
    changed = edit("edit", a, name="voice in", color_index=1)
    assert changed["changed"] and cue(a)["name"] == "voice in" and cue(a)["color_index"] == 1
    assert not edit("edit", a, name="voice in", color_index=1)["changed"]
    after_edit = cues()["markers"]
    call("history_action", action="undo")
    assert cues()["markers"] == initial
    call("history_action", action="redo")
    assert cues()["markers"] == after_edit
    moved = edit("move", a, frame=2)
    assert moved["changed"] and moved["time_seconds"] == 0.1
    assert [r["marker_save_id"] for r in cues()["markers"]] == [a, b, c]
    after_move = cues()["markers"]
    call("history_action", action="undo")
    assert cues()["markers"] == after_edit
    call("history_action", action="redo")
    assert cues()["markers"] == after_move
    deleted = edit("delete", b)
    assert deleted["deleted"]["marker_save_id"] == b
    assert [r["marker_save_id"] for r in cues()["markers"]] == [a, c]
    call("history_action", action="undo")
    assert cues()["markers"] == after_move
    call("history_action", action="redo")
    assert [r["marker_save_id"] for r in cues()["markers"]] == [a, c]
    call("history_action", action="undo")
    assert cues()["markers"] == after_move
    # New marker followed immediately by edit still has two distinct MCP history steps.
    fresh = edit("create", frame=12, name="final cut", color_index=0)
    d = fresh["marker_save_id"]
    edit("edit", d, name="final cut revised")
    call("history_action", action="undo")
    assert cue(d)["name"] == "final cut"
    call("history_action", action="undo")
    assert all(r["marker_save_id"] != d for r in cues()["markers"])
    call("history_action", action="redo")
    assert cue(d)["name"] == "final cut"
    call("history_action", action="redo")
    assert cue(d)["name"] == "final cut revised"
    now = call("get_app_state")
    assert now["timeline_marker"] == state["timeline_marker"] and now["selected_save_ids"] == state["selected_save_ids"]
    saved_markers = cues()["markers"]
    saved = call("project_action", action="save")["path"]
    document = json.loads(Path(saved).read_text(encoding="utf-8"))
    assert document["markers"] == [{"id": r["marker_save_id"], "position": r["frame"],
                                     "name": r["name"], "color": r["color_index"]} for r in saved_markers]
    assert call("project_action", action="open", path=saved)["loaded"]
    assert cues()["markers"] == saved_markers
    call("set_playback", tempo=40)
    assert cue(a)["frame"] == 2 and cue(a)["time_seconds"] == 0.05
    call("history_action", action="undo")
    assert cues()["markers"] == saved_markers
    source = Path(saved).read_bytes()
    formatted = Path(saved).with_name("formatted.miproject")
    formatted.write_bytes(b"\r\n\t  " + source + b"\n")
    assert json.loads(formatted.read_bytes()) == json.loads(source)
    assert call("project_action", action="open", path=str(formatted))["loaded"]
    assert Path(call("get_app_state")["project_file"]).resolve() == formatted.resolve()
    assert cues()["markers"] == saved_markers
    assert call("get_timeline", save_id=camera)["save_id"] == camera
    assert Path(saved).read_bytes() == source
    assert formatted.read_bytes() == b"\r\n\t  " + source + b"\n"
    malformed = Path(saved).with_name("malformed.miproject")
    malformed.write_bytes(b"\r\n\t  {")
    call("project_action", action="open", path=str(malformed), error=True)
    assert Path(call("get_app_state")["project_file"]).resolve() == formatted.resolve()
    assert cues()["markers"] == saved_markers
    print("native project JSON whitespace preserves valid formatted project and rejects malformed JSON")
    print("native timeline cue CRUD, durable identity, exact seconds, undo/redo and project persistence verified")
