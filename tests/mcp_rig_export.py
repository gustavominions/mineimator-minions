import argparse
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native resource-free rig export and import regression")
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


def timelines():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def values(doc, sid, frame):
    timeline = next(t for t in doc["timelines"] if t["id"] == sid)
    return timeline["keyframes"][str(frame)]


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-rig-") as tmp:
    directory = Path(tmp)
    call("project_action", action="new", name="rig", folder=str(directory / "project"))
    rig = call("create_object", type="folder", name="rig")["save_id"]
    before = timelines()
    character = call("create_object", type="character", name="character", parent_save_id=rig)["save_id"]
    new = {sid: t for sid, t in timelines().items() if sid not in before}
    parts = [sid for sid in new if sid != character]
    assert parts, new
    limb = parts[0]
    internal = call("create_object", type="cube", name="ik-target", parent_save_id=rig)["save_id"]
    outside = call("create_object", type="cube", name="outside")["save_id"]
    call("set_playback", playing=False, marker=0)
    call("configure_ik", save_id=limb, frame=0, ik_target_save_id=internal,
         bend_ik_target_save_id=internal)
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    doc = json.loads(scene.read_text(encoding="utf-8"))
    assert values(doc, limb, 0)["IK_TARGET"] == internal
    assert values(doc, limb, 0)["BEND_IK_TARGET"] == internal
    selected = {sid for sid, t in timelines().items() if t["selected"]}
    outfile = directory / "rig.miobject"
    result = call("export_rig", save_id=rig, output_path=str(outfile))
    assert result["saved"] and result["timeline_count"] == len(parts) + 3, result
    native = outfile.read_bytes()
    asset = json.loads(native)
    assert not asset["resources"]
    assert values(asset, limb, 0)["IK_TARGET"] == internal
    assert values(asset, limb, 0)["BEND_IK_TARGET"] == internal
    assert {sid for sid, t in timelines().items() if t["selected"]} == selected
    assert not call("get_app_state")["project_changed"]
    call("export_rig", save_id=rig, output_path=str(outfile), error=True)
    assert outfile.read_bytes() == native

    rejected = directory / "rejected.miobject"
    call("configure_ik", save_id=limb, frame=0, ik_target_save_id=outside)
    call("export_rig", save_id=rig, output_path=str(rejected), error=True)
    assert not rejected.exists()
    call("configure_ik", save_id=limb, frame=0, ik_target_save_id=internal)
    external = directory / "texture.png"
    external.write_bytes(texture())
    resource = call("import_asset", path=str(external), type="texture")["save_id"]
    call("bind_resource", save_id=internal, resource_save_id=resource, slot="texture")
    call("export_rig", save_id=rig, output_path=str(rejected), error=True)
    assert not rejected.exists()

    result = call("import_asset_to_scene", path=str(outfile))
    assert result["created_count"] == len(asset["timelines"]), result
    created = {t["save_id"]: t for t in result["created_timelines"]}
    target = next(sid for sid, t in created.items() if t["name"] == "ik-target")
    assert target != internal
    saved = call("project_action", action="save")
    doc = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    imported_limbs = [t for t in doc["timelines"] if t["id"] in created
                      and t["keyframes"].get("0", {}).get("BEND_IK_TARGET") == target]
    assert len(imported_limbs) == 1, imported_limbs
    assert imported_limbs[0]["keyframes"]["0"]["IK_TARGET"] == target
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    call("set_playback", marker=0)
    values_after = call("get_timeline", save_id=imported_limbs[0]["id"])["values"]
    assert values_after["IK_TARGET"] == target and values_after["BEND_IK_TARGET"] == target, values_after
    print("rig native export, import remap, dependency rejection and save/reopen passed")
