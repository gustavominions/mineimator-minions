import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import re
import statistics
import struct
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--editor-pid", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--control", required=True, type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(tool, *, image=False, **args):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": tool, "arguments": args}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (tool, args, result)
    if image:
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II", png[16:24]) == (192, 128)
        return hashlib.sha256(png).hexdigest()
    return json.loads(result["content"][0]["text"])


def ready(path=None):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        state = call("get_app_state")
        actual = Path(state["project_file"]).resolve() if state["project_file"] else None
        if state["assets_ready"] and not state["window_state"] and (path is None or actual == path.resolve()):
            return state
        time.sleep(0.1)
    raise AssertionError("editor was not ready")


def rss_kib():
    status = Path(f"/proc/{opts.editor_pid}/status").read_text()
    match = re.search(r"^VmRSS:\s+(\d+) kB$", status, re.M)
    assert match, status
    return int(match[1])


def native_row(offset, mode):
    with opts.trace.open("rb") as stream:
        stream.seek(offset)
        tail = stream.read().decode("utf-8", errors="replace")
    rows = [line for line in tail.splitlines() if line.startswith("SPARSE_ORDER ")]
    assert len(rows) == 1, rows
    fields = rows[0].split()
    assert fields[1] == mode, rows
    return {key: int(value) for key, value in (field.split("=") for field in fields[2:])}


ready()
with tempfile.TemporaryDirectory(prefix="sparse-order-") as directory:
    folder = Path(directory)
    call("project_action", action="new", name="sparse-seed", folder=str(folder))
    call("set_playback", tempo=30, marker=0, playing=False)
    cube = call("create_object", type="cube", name="sparse cube")["save_id"]
    camera = call("create_object", type="camera", name="sparse camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-200,-200,180], target=[0,0,0])
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_timeline_values", save_id=cube, frame=0, values={"POS_X":0,"POS_Y":0,"POS_Z":0,"ROT_Z":0,"TRANSITION":"linear"})
    call("set_timeline_values", save_id=cube, frame=2, values={"POS_X":2,"POS_Y":1,"POS_Z":0,"ROT_Z":5,"TRANSITION":"linear"})
    seed = json.loads(Path(call("project_action", action="save")["path"]).read_bytes())
    prototype = next(row for row in seed["timelines"] if row["id"] == cube)
    rest = [row for row in seed["timelines"] if row["id"] != cube]
    assert prototype["animated"] and prototype["keyframes"]
    cases = [
        ("tiny", 1, [0,3,6], 3),
        ("dense", 32, list(range(64)), 31),
        ("medium", 48, [0,24,48,72,96,128,160,192,224,256,384,512], 192),
        ("wide_dense", 16, [i*32 for i in range(129)], 2048),
        ("sparse_boundary", 64, [0,1024,2048,4095], 2048),
        ("long_sparse", 96, [0,4000,12000,25000], 12000),
        ("fractional_long", 3, [0,1,12000,25000], 12000),
    ]
    for label,count,frames,sample in cases:
        doc = copy.deepcopy(seed)
        doc["project"]["name"] = label
        doc["timelines"] = copy.deepcopy(rest)
        authored_ids = []
        for i in range(count):
            row = copy.deepcopy(prototype)
            sid = f"SPARSE{i:010d}"
            authored_ids.append(sid)
            row["id"] = sid
            row["name"] = f"{label} {i}"
            row["parent_tree_index"] = i + len(rest)
            keys = {}
            for j,frame in enumerate(frames):
                values = copy.deepcopy(prototype["keyframes"]["0"])
                values.update({"POS_X":(i%12-6)*14+j*2, "POS_Y":(i//12-4)*14+j,
                               "POS_Z":0, "ROT_Z":j%36, "TRANSITION":"linear"})
                keys[str(frame)] = values
            if label == "fractional_long":
                keys["1.5"] = keys.pop("1")
            row["keyframes"] = keys
            doc["timelines"].append(row)
        path = folder / (label + ".miproject")
        original = json.dumps(doc, ensure_ascii=True, separators=(",",":")).encode()
        path.write_bytes(original)

        def open_mode(mode):
            opts.control.write_text(mode, encoding="ascii")
            offset = opts.trace.stat().st_size
            before = time.perf_counter_ns()
            assert call("project_action", action="open", path=str(path))["loaded"]
            ready(path)
            elapsed = time.perf_counter_ns() - before
            row = native_row(offset, mode)
            row.update(wall_ns=elapsed, rss_kib=rss_kib(), workload=label, mode=mode)
            assert path.read_bytes() == original
            return row

        # Warm each path in the same editor. No render/save included inside the timed region.
        open_mode("A")
        open_mode("B")
        expected_bytes = None
        expected_png = None
        rows = []
        for r,mode in enumerate("ABBAABBA"):
            row = open_mode(mode)
            if mode == "A":
                assert row["sparse_tracks"] == 0 and row["sparse_entries"] == 0
            if mode == "B":
                if label in ("sparse_boundary", "long_sparse"):
                    assert row["sparse_tracks"] == count and row["sparse_entries"] == count*len(frames), row
                    assert row["avoided_slots"] == count*(frames[-1]+1), row
                else:
                    assert row["sparse_tracks"] == 0 and row["sparse_entries"] == 0, row
            if mode == "A":
                assert row["dense_slots"] >= count*(frames[-1]+1), row
            dest = folder / f"{label}-canonical-{r}.miproject"
            assert call("project_action", action="save", path=str(dest))["saved"]
            persisted = dest.read_bytes()
            saved = json.loads(persisted)
            saved_rows = {row["id"]: row for row in saved["timelines"]}
            assert all(sid in saved_rows for sid in authored_ids)
            for i,sid in enumerate(authored_ids):
                positions = [float(key) for key in saved_rows[sid]["keyframes"]]
                expected = [float(frame) for frame in frames]
                if label == "fractional_long":
                    expected[1] = 1.5
                assert positions == expected, (label,sid,positions,expected)
            png = call("render_camera_frame", image=True, camera_save_id=camera, renderer="standard",
                       frame=sample, width=192, height=128, samples=1)
            if expected_bytes is None:
                expected_bytes, expected_png = persisted, png
            assert persisted == expected_bytes and png == expected_png, (label,mode,r,png,expected_png)
            assert path.read_bytes() == original
            row["source_sha256"] = hashlib.sha256(original).hexdigest()
            row["persisted_sha256"] = hashlib.sha256(persisted).hexdigest()
            row["png_sha256"] = png
            print("sparse-order-run " + json.dumps(row, sort_keys=True), flush=True)
            rows.append(row)
        for mode in "AB":
            selected = [r for r in rows if r["mode"] == mode]
            summary = {"workload":label,"mode":mode}
            for key in ("native_ns","wall_ns","keyframe_ns","preflight_ns","rss_kib","dense_slots",
                        "sparse_entries","avoided_slots","dense_tracks","sparse_tracks","variant_bytes"):
                summary[key] = statistics.median(r[key] for r in selected)
            print("sparse-order-summary " + json.dumps(summary, sort_keys=True), flush=True)
        print("native sparse-order exact source, ordered keys, persisted bytes and PNG: " + label, flush=True)
print("native adaptive sparse order ABBA exact output and branch controls passed", flush=True)
