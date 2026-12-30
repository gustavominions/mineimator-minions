import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import statistics
import struct
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--mode", choices=("insert", "sort"), required=True)
parser.add_argument("--objects", type=int, default=1024)
parser.add_argument("--groups", type=int, default=5)
parser.add_argument("--output", required=True, type=Path)
opts = parser.parse_args()
assert 128 <= opts.objects <= 4096 and 3 <= opts.groups <= 20
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return result if raw else json.loads(result["content"][0]["text"])

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-depth-sort-") as tmp:
    call("project_action", action="new", name="depth bench", folder=tmp)
    camera = call("create_object", type="camera", name="depth camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-200, 0, 30], target=[0, 0, 30])
    call("add_keyframe", save_id=camera, frame=0, values={"POS_X": -200, "POS_Y": 0, "POS_Z": 30})
    call("add_keyframe", save_id=camera, frame=10, values={"POS_X": -260, "POS_Y": 12, "POS_Z": 30})
    call("add_keyframe", save_id=camera, frame=20, values={"POS_X": -180, "POS_Y": -12, "POS_Z": 30})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False,
         sky_time=45, sky_color="#7090A0", twilight=False, brightness=1)
    custom = {}
    names = []
    for i in range(48):
        name = f"depth {i:05d}"
        x = (i % 8) * 3
        y = ((i // 8) % 3 - 1) * 12
        z = 18 + (i % 4) * 8
        if i >= 32:
            y += 6000 if i % 2 == 0 else -6000
        values = {"POS_X": x, "POS_Y": y, "POS_Z": z, "ALPHA": 0.45,
                  "RGB_MUL": ("#C04040", "#4080C0", "#40A060")[i % 3]}
        call("create_object", type="cube", name=name, values=values)
        names.append(name)
    call("set_playback", marker=5, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"]
    path = Path(saved["path"])
    document = json.loads(path.read_text(encoding="utf-8"))
    by_name = {entry["name"]: entry for entry in document["timelines"]}
    assert set(names).issubset(by_name)
    for i in range(0, 16):
        name = names[i]
        depth = (-3, -1, 1, 3)[i % 4]
        by_name[name]["render_depth_custom"] = True
        by_name[name]["render_depth"] = depth
        custom[name] = depth
    ids = {entry["id"] for entry in document["timelines"]}
    next_index = max(entry["parent_tree_index"] for entry in document["timelines"]) + 1
    for i in range(48, opts.objects):
        donor = names[32 + (i - 48) % 16]
        clone = copy.deepcopy(by_name[donor])
        name = f"depth {i:05d}"
        sid = f"depthbench{i:08d}"
        assert sid not in ids
        ids.add(sid)
        clone["id"] = sid
        clone["name"] = name
        clone["parent_tree_index"] = next_index
        next_index += 1
        document["timelines"].append(clone)
        names.append(name)
    path.write_text(json.dumps(document, separators=(",", ":")), encoding="utf-8")
    assert call("project_action", action="open", path=str(path))["loaded"]
    call("set_playback", marker=5, playing=False)
    assert call("project_action", action="save")["saved"]
    state = call("get_app_state")
    assert state["timeline_marker"] == 5
    frames = [0, 10, 20, 0]
    auto_names = set(names) - custom.keys()
    rows = []
    expected = {}
    for renderer in ("quick", "standard", "realistic"):
        for group in range(opts.groups + 1):
            records = []
            for frame in frames:
                t = time.perf_counter()
                result = call("render_camera_frame", raw=True, profile=True, renderer=renderer,
                              camera_save_id=camera, width=160, height=90, samples=2, frame=frame)
                wall = (time.perf_counter() - t) * 1000
                meta = json.loads(result["content"][0]["text"])
                png = base64.b64decode(result["content"][1]["data"], validate=True)
                assert meta["frame"] == frame and struct.unpack(">II", png[16:24]) == (160, 90)
                assert meta["depth_sort_dropped"] == 0
                events = meta["depth_sort_events"]
                assert events, (renderer, frame, meta)
                orders = []
                for event in events:
                    assert event["automatic"] == len(auto_names), event
                    assert event["custom_negative"] == event["custom_positive"] == 8, event
                    assert event["sorted"] == (opts.mode == "sort"), event
                    neg, pos = event["negative"], event["positive"]
                    assert len(neg) == 8 and len(pos) == len(auto_names) + 8
                    assert set(neg) == {name for name, depth in custom.items() if depth < 0}
                    assert set(pos[:8]) == {name for name, depth in custom.items() if depth > 0}
                    assert set(pos[8:]) == auto_names
                    assert [custom[name] for name in neg] == sorted(custom[name] for name in neg)
                    assert [custom[name] for name in pos[:8]] == sorted(custom[name] for name in pos[:8])
                    orders.append((neg, pos))
                record = {"frame": frame, "png_sha256": hashlib.sha256(png).hexdigest(),
                          "orders": orders, "sort_ms": sum(event["cpu_ms"] for event in events),
                          "events": len(events), "wall_ms": wall,
                          "render_ms": meta["timing_ms"]["render"], "preview_ms": meta["timing_ms"]["total"]}
                parity = (record["png_sha256"], record["orders"])
                key = (renderer, frame)
                if key in expected:
                    assert expected[key] == parity, (renderer, frame)
                else:
                    expected[key] = parity
                assert call("get_app_state") == state
                records.append(record)
            assert records[0]["png_sha256"] == records[-1]["png_sha256"]
            assert len({record["png_sha256"] for record in records}) >= 2
            if group:
                rows.append({"renderer": renderer, "group": group, "records": records})
                print("DEPTH_SORT_GROUP", renderer, group,
                      sum(record["sort_ms"] for record in records),
                      sum(record["render_ms"] for record in records), flush=True)
    opts.output.write_text(json.dumps({"mode": opts.mode, "objects": opts.objects,
                                       "groups": opts.groups, "rows": rows}), encoding="utf-8")
print("exact native depth order, tie order, custom prefixes, moving camera PNGs and editor state")
