import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="noninteractive block creation regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def requests(calls):
    global rid
    batch = []
    for name, args in calls:
        rid += 1
        batch.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                      "params": {"name": name, "arguments": args}})
    return batch


def call_batch(*calls):
    batch = requests(calls)
    req = urllib.request.Request(url, json.dumps(batch).encode(),
                                 headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    by_id = {entry["id"]: entry for entry in reply}
    assert len(by_id) == len(reply) == len(batch), reply
    outputs = []
    for entry in batch:
        result = by_id[entry["id"]]
        assert "error" not in result, (entry, result)
        result = result["result"]
        assert not result.get("isError", False), (entry, result)
        outputs.append(json.loads(result["content"][0]["text"]))
    return outputs


def call(name, /, **args):
    return call_batch((name, args))[0]


def assert_idle(state):
    assert state["placing"] is False, ("MCP block creation initiated native mouse placement", state)


def check_pose(sid, name, parent, position):
    timeline = call("get_timeline", save_id=sid)
    assert timeline["name"] == name and timeline["type"].lower() == "block", timeline
    assert timeline.get("parent_save_id") == parent, timeline
    values = timeline["values"]
    actual = [values["POS_X"], values["POS_Y"], values["POS_Z"]]
    assert actual == position, (actual, position)
    return timeline["world_pos"]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-noninteractive-block-") as tmp:
    call("project_action", action="new", name="noninteractive-block", folder=tmp)
    parent = call("create_object", type="folder", name="block-parent")["save_id"]
    assert_idle(call("get_app_state"))
    first, state = call_batch(
        ("create_object", {"type": "block", "name": "stone-test", "block_name": "stone",
                           "parent_save_id": parent}),
        ("get_app_state", {}))
    assert first["type"].lower() == "block" and first.get("parent_save_id") == parent, first
    assert_idle(state)
    stone = first["save_id"]
    first_pos = [37, -11, 18]
    call("set_timeline_values", save_id=stone, frame=0, values=dict(zip(("POS_X", "POS_Y", "POS_Z"), first_pos)))
    call("set_playback", marker=0, playing=False)

    second_pos = [-21, 15, 42]
    second, state = call_batch(
        ("create_object", {"type": "block", "name": "dirt-test", "block_name": "dirt",
                           "parent_save_id": parent, "values": dict(zip(("POS_X", "POS_Y", "POS_Z"), second_pos))}),
        ("get_app_state", {}))
    assert_idle(state)
    dirt = second["save_id"]
    assert stone != dirt
    call("set_playback", marker=0, playing=False)
    stone_world = check_pose(stone, "stone-test", parent, first_pos)
    dirt_world = check_pose(dirt, "dirt-test", parent, second_pos)
    assert_idle(call("get_app_state"))

    saved = call("project_action", action="save")
    assert saved["saved"], saved
    path = Path(saved["path"])
    native = json.loads(path.read_text(encoding="utf-8"))
    blocks = {entry["id"]: entry["block"]["name"] for entry in native["timelines"] if "block" in entry}
    assert blocks.get(stone) == "stone" and blocks.get(dirt) == "dirt", blocks

    call("project_action", action="open", path=str(path))
    call("set_playback", marker=0, playing=False)
    assert_idle(call("get_app_state"))
    assert check_pose(stone, "stone-test", parent, first_pos) == stone_world
    assert check_pose(dirt, "dirt-test", parent, second_pos) == dirt_world

print("MCP creates native blocks with the requested materials, parent and stable pose without interactive placement")
