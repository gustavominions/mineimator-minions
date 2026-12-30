import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="scene query regression test for a disposable editor")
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


def page(**kwargs):
    result = call("list_timelines", **kwargs)
    assert result["count"] == len(result["timelines"])
    return result


def ids(rows):
    return [row["save_id"] for row in rows]


def query_all(expected, **filters):
    offset = 0
    observed = []
    while True:
        result = page(offset=offset, limit=2, **filters)
        assert result["page"]["total"] == len(expected), result
        assert result["page"]["offset"] == offset and result["page"]["limit"] == 2
        observed.extend(result["timelines"])
        next_offset = result["page"]["next_offset"]
        if next_offset is None:
            break
        assert next_offset == offset + result["count"] and next_offset > offset
        offset = next_offset
    assert observed == expected, (filters, observed, expected)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-scene-query-") as tmp:
    call("project_action", action="new", name="scene-query", folder=tmp)
    folder = call("create_object", type="folder", name="shot")["save_id"]
    cam_a = call("create_object", type="camera", name="Shot Camera")["save_id"]
    cam_b = call("create_object", type="camera", name="shot camera", parent_save_id=folder)["save_id"]
    light = call("create_object", type="point_light", name="Key Light", parent_save_id=folder)["save_id"]
    cube = call("create_object", type="cube", name="prop")["save_id"]
    call("set_playback", marker=0, playing=False)
    call("select_timelines", save_ids=[cam_a, light])
    call("rename_timeline", save_id=cube, new_name="hero prop")
    call("project_action", action="save")
    legacy = call("list_timelines")
    assert set(legacy) == {"count", "timelines"}
    rows = legacy["timelines"]
    byid = {row["save_id"]: row for row in rows}
    assert len(byid) == len(rows) == legacy["count"] >= 5
    assert {folder, cam_a, cam_b, light, cube} <= set(byid)
    assert byid[cam_b]["parent_save_id"] == folder and byid[light]["parent_save_id"] == folder
    assert byid[cam_a]["type_id"] == byid[cam_b]["type_id"] != byid[light]["type_id"]
    state = call("get_app_state")
    assert not state["project_changed"]
    query_all(rows)
    type_ids = [byid[cam_a]["type_id"], byid[light]["type_id"]]
    query_all([r for r in rows if r["type_id"] in type_ids], type_ids=type_ids)
    query_all([r for r in rows if r.get("parent_save_id")==folder], parent_save_id=folder)
    query_all([r for r in rows if "parent_save_id" not in r], parent_save_id=None)
    query_all([r for r in rows if "camera" in r["name"].lower()], name_contains="CAMERA")
    query_all([r for r in rows if r["selected"]], selected=True)
    query_all([r for r in rows if not r["selected"]], selected=False)
    query_all([r for r in rows if r["type_id"] in type_ids and r.get("parent_save_id")==folder
               and "camera" in r["name"].lower()], type_ids=type_ids,
              parent_save_id=folder, name_contains="camera")
    identity = {"id","save_id","name","type","type_id","parent_save_id","selected","hide","lock","ghost"}
    query_all([{k:v for k,v in row.items() if k in identity} for row in rows], compact=True)
    no_match = page(name_contains="nonexistent unique name 2054")
    assert no_match == {"count":0, "timelines":[], "page":{"offset":0,"limit":128,"total":0,"next_offset":None}}
    assert page(offset=2147483647, limit=1)["page"]["next_offset"] is None
    default_page = page(compact=False)
    assert default_page["timelines"] == rows[:128] and default_page["page"]["limit"] == 128
    for invalid in (
        {"offset":-1}, {"offset":1.5}, {"offset":"0"}, {"offset":2147483648},
        {"limit":0}, {"limit":257}, {"limit":1.5}, {"limit":True},
        {"type_ids":[]}, {"type_ids":"1"}, {"type_ids":[1,1]}, {"type_ids":[-1]},
        {"type_ids":[1.5]}, {"type_ids":list(range(33))}, {"type_ids":[True]},
        {"parent_save_id":42}, {"parent_save_id":""}, {"parent_save_id":"x"*257},
        {"name_contains":""}, {"name_contains":True}, {"name_contains":"x"*257},
        {"selected":1}, {"compact":None},
    ):
        call("list_timelines", error=True, **invalid)
    assert call("list_timelines") == legacy
    assert call("get_app_state") == state
    assert set(ids(page(type_ids=type_ids)["timelines"])) == {r["save_id"] for r in rows if r["type_id"] in type_ids}
    call("history_action", action="undo")
    assert call("get_timeline", save_id=cube)["name"] == "prop"
    call("history_action", action="redo")
    assert call("get_timeline", save_id=cube)["name"] == "hero prop"

print("scene query pagination, filters, compact identity, validation and native history passed")
