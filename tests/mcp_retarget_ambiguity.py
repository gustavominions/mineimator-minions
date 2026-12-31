import argparse
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native ambiguous rig retarget regression")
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
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))


def texture():
    pixels = b"".join(b"\0" + bytes((32, 64, 127, 255)) * 16 for _ in range(16))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))



assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-retarget-") as tmp:
    directory = Path(tmp)
    call("project_action", action="new", name="retarget", folder=str(directory / "project"))

    def model(label, names, display_names=None):
        model_dir = directory / label
        model_dir.mkdir()
        model_file = model_dir / f"{label}.mimodel"
        diffuse = f"{label}.png"
        (model_dir / diffuse).write_bytes(texture())
        doc = {"name": label, "texture": diffuse, "texture_size": [16, 16],
               "parts": [{"name": name, "position": [i*5, 0, 0],
                          "shapes": [{"type": "block", "from": [0, 0, 0], "to": [4, 4, 4], "uv": [0, 0]}]}
                         for i, name in enumerate(names)]}
        model_file.write_text(json.dumps(doc), encoding="utf-8")
        imported = call("import_asset_to_scene", path=str(model_file))
        rows = imported["created_timelines"]
        roots = [t["save_id"] for t in rows if "parent_save_id" not in t]
        parts = {t["name"]: t["save_id"] for t in rows if "parent_save_id" in t}
        labels = names if display_names is None else display_names
        assert len(roots) == 1 and set(parts) == set(labels), rows
        return roots[0], {name: parts[label] for name, label in zip(names, labels)}

    source, sp = model("source", ["Arm A", "Arm-A", "Head"])
    target, tp = model("target", ["arm_a", "head"], ["Arm a", "Head"])
    call("set_playback", marker=0, playing=False)
    for part, value in (("Arm A", 11), ("Arm-A", 22), ("Head", 33)):
        call("set_timeline_values", save_id=sp[part], frame=0, values={"ROT_X": value})
    for part, value in (("arm_a", 7), ("head", 9)):
        call("set_timeline_values", save_id=tp[part], frame=0, values={"ROT_X": value})
    call("set_playback", marker=0, playing=False)
    def angle(sid):
        return call("get_timeline", save_id=sid)["values"]["ROT_X"]
    assert [angle(sp[p]) for p in ("Arm A", "Arm-A", "Head")] == [11, 22, 33]
    assert [angle(tp[p]) for p in ("arm_a", "head")] == [7, 9]
    report = call("retarget_pose", source_save_id=source, target_save_id=target)
    call("set_playback", marker=0, playing=False)
    assert [angle(sp[p]) for p in ("Arm A", "Arm-A", "Head")] == [11, 22, 33]
    assert report["matched_count"] == 1 and report["unmatched"] == ["arm_a"], report
    assert report["matched"] == [{"target": "head", "source": "Head"}], report
    assert angle(tp["arm_a"]) == 7 and angle(tp["head"]) == 33, report
    saved = call("project_action", action="save")
    assert saved["saved"] and call("project_action", action="open", path=saved["path"])["loaded"]
    call("set_playback", marker=0, playing=False)
    assert angle(tp["arm_a"]) == 7 and angle(tp["head"]) == 33
    call("project_action", action="new", name="retarget-finished", folder=str(directory / "done"))
print("native retarget leaves ambiguous target unchanged and applies unique bone")
