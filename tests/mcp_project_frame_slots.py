import argparse
import copy
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
args = parser.parse_args()
url = f"http://127.0.0.1:{args.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(name, /, *, error=False, **params):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": params}
    }).encode(), headers={"Content-Type":"application/json", "Accept":"application/json"})
    with opener.open(request, timeout=120) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError")) == error, (name, params, result)
    return json.loads(result["content"][0]["text"])


def track(sid):
    return call("get_timeline", save_id=sid)


def authored(sid):
    return [(k["frame"], k["values"].get("POS_X", 0), k["curve"]) for k in track(sid)["keyframes"]]


def frames(doc, sid):
    return next(row for row in doc["timelines"] if row["id"] == sid)["keyframes"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-frame-slots-") as directory:
    root = Path(directory)
    call("project_action", action="new", name="slot seed", folder=directory)
    call("set_playback", tempo=30, marker=0, playing=False)
    cube = call("create_object", type="cube", name="slot cube")["save_id"]
    other = call("create_object", type="cube", name="unrelated", values={"POS_Y":18})["save_id"]
    for frame, x in ((0, 0), (1, 10), (10, 20)):
        call("set_timeline_values", save_id=cube, frame=frame, values={"POS_X":x, "TRANSITION":"linear"})
    call("select_timelines", save_ids=[other])
    path = Path(call("project_action", action="save")["path"])
    saved = path.read_bytes()
    seed = json.loads(saved)
    original = authored(cube)
    assert [k[:2] for k in original] == [(0,0),(1,10),(10,20)], original
    assert set(frames(seed,cube)) == {"0","1","10"}

    canonical = root/"canonical.miproject"
    canonical.write_bytes(saved)
    fractional = copy.deepcopy(seed)
    keys = frames(fractional,cube)
    keys["1.5"] = keys.pop("1")
    fractional_path = root/"fractional.miproject"
    fractional_path.write_bytes(json.dumps(fractional,separators=(",",":")).encode())
    alternate = copy.deepcopy(seed)
    keys = frames(alternate,cube)
    keys["01"] = keys.pop("1")
    alternate_path = root/"alternate.miproject"
    alternate_path.write_bytes(json.dumps(alternate,separators=(",",":")).encode())
    ambiguous = copy.deepcopy(seed)
    keys = frames(ambiguous,cube)
    keys["01"] = dict(keys["1"],POS_X=33)
    ambiguous_path = root/"ambiguous.miproject"
    ambiguous_path.write_bytes(json.dumps(ambiguous,separators=(",",":")).encode())
    source_bytes = {p:p.read_bytes() for p in (path,canonical,fractional_path,alternate_path,ambiguous_path)}

    call("rename_timeline", save_id=cube, new_name="unsaved rename")
    state = call("get_app_state")
    selected = state["selected_save_ids"]
    current, unrelated = track(cube), track(other)
    assert state["project_changed"] and current["name"] == "unsaved rename"
    rejected = call("project_action", action="open", path=str(ambiguous_path), error=True)
    assert rejected["loaded"] is False and rejected["path"] == str(ambiguous_path), rejected
    assert call("get_app_state") == state
    assert track(cube) == current and track(other) == unrelated
    assert all(p.read_bytes() == data for p,data in source_bytes.items())
    assert call("history_action", action="undo")["ok"]
    assert track(cube)["name"] == "slot cube" and authored(cube) == original
    assert call("history_action", action="redo")["ok"]
    assert track(cube)["name"] == "unsaved rename" and authored(cube) == original
    assert call("get_app_state")["selected_save_ids"] == selected

    for label, source, expected in (
        ("canonical",canonical,original),
        ("fractional",fractional_path,[(1.5 if f==1 else f,x,curve) for f,x,curve in original]),
        ("alternate",alternate_path,original),
    ):
        assert call("project_action", action="open", path=str(source))["loaded"]
        assert authored(cube) == expected, (label,authored(cube),expected)
        output = root/(label+"-saved.miproject")
        assert call("project_action", action="save", path=str(output))["saved"]
        keys = frames(json.loads(output.read_bytes()),cube)
        assert [(float(f), v.get("POS_X",0)) for f,v in keys.items()] == [k[:2] for k in expected], (label,keys)
        assert call("project_action", action="open", path=str(output))["loaded"]
        assert authored(cube) == expected, (label,authored(cube),expected)
        assert all(p.read_bytes() == data for p,data in source_bytes.items())
    assert call("project_action", action="open", path=str(canonical))["loaded"]
    assert authored(cube) == original
    assert call("get_app_state")["assets_ready"]
print("native ambiguous frame slots rejected before reset; canonical and fractional roundtrips passed",flush=True)
