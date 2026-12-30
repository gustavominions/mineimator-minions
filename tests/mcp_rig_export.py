import argparse
import hashlib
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
    capabilities = {sid: call("configure_ik", save_id=sid) for sid in parts}
    ik_limb = next(sid for sid, cap in capabilities.items() if cap["ik_supported"])
    bend_limb = next(sid for sid, cap in capabilities.items() if cap["bend_ik_supported"])
    internal = call("create_object", type="cube", name="ik-target", parent_save_id=rig)["save_id"]
    outside = call("create_object", type="cube", name="outside")["save_id"]
    call("set_playback", playing=False, marker=0)
    ik_modifier = call("configure_ik", save_id=ik_limb, frame=0, ik_target_save_id=internal,
                       ik_blend=1)["ik_modifier_save_id"]
    bend_modifier = call("configure_ik", save_id=bend_limb, frame=0, bend_ik_target_save_id=internal,
                         bend_ik_influence=1)["bend_ik_modifier_save_id"]
    assert ik_modifier and bend_modifier and ik_modifier != bend_modifier
    assert call("configure_ik", save_id=ik_limb)["ik_modifier_save_id"] == ik_modifier
    assert call("configure_ik", save_id=bend_limb)["bend_ik_modifier_save_id"] == bend_modifier
    assert call("configure_ik", save_id=ik_limb, frame=0,
                ik_target_save_id=internal)["ik_modifier_save_id"] == ik_modifier
    call("set_playback", marker=0)
    assert call("get_timeline", save_id=ik_limb)["values"]["IK_TARGET"] == internal
    assert call("get_timeline", save_id=bend_limb)["values"]["BEND_IK_TARGET"] == internal
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    doc = json.loads(scene.read_text(encoding="utf-8"))
    assert values(doc, ik_modifier, 0)["IK_TARGET"] == internal
    assert values(doc, bend_modifier, 0)["BEND_IK_TARGET"] == internal
    selected = {sid for sid, t in timelines().items() if t["selected"]}
    outfile = directory / "rig.miobject"
    result = call("export_rig", save_id=rig, output_path=str(outfile))
    assert result["saved"] and result["timeline_count"] == len(parts) + 5, result
    native = outfile.read_bytes()
    asset = json.loads(native)
    assert not asset["resources"]
    assert values(asset, ik_modifier, 0)["IK_TARGET"] == internal
    assert values(asset, bend_modifier, 0)["BEND_IK_TARGET"] == internal
    assert {sid for sid, t in timelines().items() if t["selected"]} == selected
    assert not call("get_app_state")["project_changed"]
    call("export_rig", save_id=rig, output_path=str(outfile), error=True)
    assert outfile.read_bytes() == native

    rejected = directory / "rejected.miobject"
    call("configure_ik", save_id=ik_limb, frame=0, ik_target_save_id=outside)
    call("export_rig", save_id=rig, output_path=str(rejected), error=True)
    assert not rejected.exists()
    call("configure_ik", save_id=ik_limb, frame=0, ik_target_save_id=internal)
    external = directory / "texture.png"
    external.write_bytes(texture())
    resource = call("import_asset", path=str(external), type="texture")["save_id"]
    call("bind_resource", save_id=internal, resource_save_id=resource, slot="texture")
    call("export_rig", save_id=rig, output_path=str(rejected), error=True)
    assert not rejected.exists()

    package_file = directory / "package" / "textured.miobject"
    package_result = call("export_rig", save_id=rig, output_path=str(package_file), include_resources=True)
    assert package_result["saved"] and package_result["resource_count"] == 1, package_result
    package_asset = json.loads(package_file.read_bytes())
    assert len(package_asset["resources"]) == 1
    packaged_resource = package_asset["resources"][0]
    assert packaged_resource["id"] == resource
    image_file = package_file.parent / packaged_resource["filename"]
    assert image_file.read_bytes() == external.read_bytes()
    package_manifest = package_file.parent / "rig-package.json"
    manifest_bytes = package_manifest.read_bytes()
    manifest = json.loads(manifest_bytes)
    assert package_asset["rig_package"] == manifest["version"] == 1
    assert manifest["asset"] == package_file.name
    assert manifest["resources"] == [{"id": resource, "type": packaged_resource["type"],
                                      "file": image_file.name, "dependencies": []}]
    assert set(package_file.parent.iterdir()) == {package_file, image_file, package_manifest}
    for path in (package_file, image_file):
        data = path.read_bytes()
        assert manifest["files"][path.name] == {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    package_bytes = package_file.read_bytes()
    call("export_rig", save_id=rig, output_path=str(package_file), include_resources=True, error=True)
    assert package_file.read_bytes() == package_bytes and image_file.read_bytes() == external.read_bytes()
    local_image = scene.parent / packaged_resource["filename"]
    saved_image = directory / "held-image"
    local_image.rename(saved_image)
    try:
        missing_package = directory / "missing-package" / "rig.miobject"
        call("export_rig", save_id=rig, output_path=str(missing_package), include_resources=True, error=True)
        assert not missing_package.parent.exists()
    finally:
        saved_image.rename(local_image)

    result = call("import_asset_to_scene", path=str(outfile))
    assert result["created_count"] == len(asset["timelines"]), result
    created = {t["save_id"]: t for t in result["created_timelines"]}
    target = next(sid for sid, t in created.items() if t["name"] == "ik-target")
    assert target != internal
    saved = call("project_action", action="save")
    doc = json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    imported_modifiers = {}
    for key in ("IK_TARGET", "BEND_IK_TARGET"):
        matches = [t for t in doc["timelines"] if t["id"] in created
                   and t["keyframes"].get("0", {}).get(key) == target]
        assert len(matches) == 1, (key, matches)
        assert matches[0]["parent"] in created
        imported_modifiers[key] = matches[0]
    assert imported_modifiers["IK_TARGET"]["id"] != imported_modifiers["BEND_IK_TARGET"]["id"]
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    call("set_playback", marker=0)
    for key, modifier in imported_modifiers.items():
        details = call("get_timeline", save_id=modifier["id"])
        frame = next(k for k in details["keyframes"] if k["frame"] == 0)
        assert frame["values"][key] == target, frame
        assert details["values"][key] == target, details
        parent = call("get_timeline", save_id=modifier["parent"])
        assert parent["values"][key] == target, parent

    legacy_file = package_file.parent / "legacy.miobject"
    legacy_file.write_bytes(native)
    try:
        call("project_action", action="new", name="legacy-near-package", folder=str(directory / "legacy-near-package"))
        result = call("import_asset_to_scene", path=str(legacy_file))
        assert result["created_count"] == len(asset["timelines"]), result
    finally:
        legacy_file.unlink()
    fresh_project = directory / "fresh-project"
    call("project_action", action="new", name="package-import", folder=str(fresh_project))
    assert call("project_action", action="save")["saved"]
    before_resources = call("list_resources")["resources"]
    before_timelines = timelines()
    def rejected_package():
        call("import_asset_to_scene", path=str(package_file), error=True)
        assert call("list_resources")["resources"] == before_resources
        assert timelines() == before_timelines
        assert not call("get_app_state")["project_changed"]
    hidden_manifest = directory / "held-manifest.json"
    package_manifest.rename(hidden_manifest)
    try:
        rejected_package()
        reordered = json.loads(package_bytes)
        marker = reordered.pop("rig_package")
        reordered["rig_package"] = marker
        reordered_bytes = json.dumps(reordered).encode()
        assert reordered_bytes.index(b'"rig_package"') > 128
        package_file.write_bytes(reordered_bytes)
        rejected_package()
    finally:
        package_file.write_bytes(package_bytes)
        hidden_manifest.rename(package_manifest)
    original_image = image_file.read_bytes()
    image_file.write_bytes(original_image + b"changed")
    try:
        rejected_package()
    finally:
        image_file.write_bytes(original_image)
    occupied = fresh_project / image_file.name
    occupied.write_bytes(b"unrelated project data")
    try:
        rejected_package()
        assert occupied.read_bytes() == b"unrelated project data"
    finally:
        occupied.unlink()
    bad_asset = json.loads(package_bytes)
    bad_asset["resources"][0]["type"] = "pack"
    bad_bytes = json.dumps(bad_asset).encode()
    bad_manifest = json.loads(manifest_bytes)
    bad_manifest["resources"][0]["type"] = "pack"
    bad_manifest["files"][package_file.name] = {"size": len(bad_bytes), "sha256": hashlib.sha256(bad_bytes).hexdigest()}
    package_file.write_bytes(bad_bytes)
    package_manifest.write_text(json.dumps(bad_manifest), encoding="utf-8")
    try:
        rejected_package()
    finally:
        package_file.write_bytes(package_bytes)
        package_manifest.write_bytes(manifest_bytes)
    result = call("import_asset_to_scene", path=str(package_file))
    assert result["created_count"] == len(package_asset["timelines"]), result
    target = next(t["save_id"] for t in result["created_timelines"] if t["name"] == "ik-target")
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    def check_package():
        document = json.loads(scene.read_bytes())
        timeline = next(t for t in document["timelines"] if t["id"] == target)
        template = next(t for t in document["templates"] if t["id"] == timeline["temp"])
        texture_id = template["shape"]["tex"]
        texture_resource = next(r for r in document["resources"] if r["id"] == texture_id)
        assert (scene.parent / texture_resource["filename"]).read_bytes() == external.read_bytes()
    check_package()
    assert call("project_action", action="open", path=str(scene))["loaded"]
    assert call("project_action", action="save")["saved"]
    check_package()
    call("project_action", action="new", name="model-source", folder=str(directory / "model-project"))
    model_dir = directory / "model-input"
    model_dir.mkdir()
    model_file = model_dir / "fixture.mimodel"
    model = {
        "name": "fixture",
        "texture": "model-diffuse.png",
        "texture_normal": "model-normal.png",
        "texture_size": [16, 16],
        "parts": [{"name": "body", "position": [0, 0, 0],
                   "shapes": [{"type": "block", "from": [0, 0, 0], "to": [4, 4, 4], "uv": [0, 0]}]}],
    }
    model_file.write_text(json.dumps(model), encoding="utf-8")
    for name in ("model-diffuse.png", "model-normal.png", "unrelated.png"):
        (model_dir / name).write_bytes(texture())
    result = call("import_asset_to_scene", path=str(model_file))
    assert result["created_count"] >= 2, result
    model_root = next(t["save_id"] for t in result["created_timelines"] if "parent_save_id" not in t)
    saved = call("project_action", action="save")
    model_project = Path(saved["path"]).parent
    expected_files = {name: (model_project / name).read_bytes()
                      for name in ("fixture.mimodel", "model-diffuse.png", "model-normal.png")}
    model_package = directory / "model-package" / "rig.miobject"
    result = call("export_rig", save_id=model_root, output_path=str(model_package), include_resources=True)
    assert result["saved"] and result["resource_count"] == 1, result
    assert {p.name for p in model_package.parent.iterdir()} == {"rig.miobject", "rig-package.json", *expected_files}
    manifest_model = json.loads((model_package.parent / "rig-package.json").read_bytes())
    assert manifest_model["version"] == 1 and manifest_model["asset"] == model_package.name
    assert len(manifest_model["resources"]) == 1
    model_entry = manifest_model["resources"][0]
    assert model_entry["type"] == "model" and model_entry["file"] == "fixture.mimodel"
    assert set(model_entry["dependencies"]) == {"model-diffuse.png", "model-normal.png"}
    for name, data in expected_files.items():
        assert (model_package.parent / name).read_bytes() == data
        assert manifest_model["files"][name] == {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    local_normal = model_project / "model-normal.png"
    aside = directory / "held-normal.png"
    local_normal.rename(aside)
    try:
        rejected_model = directory / "missing-model-dependency" / "rig.miobject"
        call("export_rig", save_id=model_root, output_path=str(rejected_model), include_resources=True, error=True)
        assert not rejected_model.parent.exists()
    finally:
        aside.rename(local_normal)

    call("project_action", action="new", name="model-import", folder=str(directory / "model-imported"))
    result = call("import_asset_to_scene", path=str(model_package))
    assert result["created_count"] >= 2, result
    imported_root = next(t["save_id"] for t in result["created_timelines"] if "parent_save_id" not in t)
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    document = json.loads(scene.read_bytes())
    timeline = next(t for t in document["timelines"] if t["id"] == imported_root)
    template = next(t for t in document["templates"] if t["id"] == timeline["temp"])
    model_resource = next(r for r in document["resources"] if r["id"] == template["model"])
    assert (scene.parent / model_resource["filename"]).read_bytes() == expected_files["fixture.mimodel"]
    assert all((scene.parent / name).is_file() for name in ("model-diffuse.png", "model-normal.png"))
    assert call("project_action", action="open", path=str(scene))["loaded"]
    assert call("get_timeline", save_id=imported_root)["save_id"] == imported_root
    repeated_dir = directory / "repeated-model-package"
    repeated_dir.mkdir()
    repeated_file = repeated_dir / "rig.miobject"
    repeated_asset = json.loads(model_package.read_bytes())
    original_ids = {entry["id"] for key in ("templates", "timelines", "resources") for entry in repeated_asset[key]}
    remap = {sid: sid + "-copy" for sid in original_ids}
    def renamed(value):
        if isinstance(value, dict):
            return {key: renamed(item) for key, item in value.items()}
        if isinstance(value, list):
            return [renamed(item) for item in value]
        return remap.get(value, value) if isinstance(value, str) else value
    for key in ("templates", "timelines", "resources"):
        copies = [renamed(item) for item in repeated_asset[key]]
        if key == "timelines":
            for item in copies:
                if item["parent"] == "root":
                    item["parent_tree_index"] += len(repeated_asset["timelines"])
        repeated_asset[key].extend(copies)
    repeated_bytes = json.dumps(repeated_asset).encode()
    repeated_file.write_bytes(repeated_bytes)
    repeated_manifest = json.loads((model_package.parent / "rig-package.json").read_bytes())
    repeated_manifest["resources"].extend(renamed(repeated_manifest["resources"]))
    repeated_manifest["files"]["rig.miobject"] = {"size": len(repeated_bytes), "sha256": hashlib.sha256(repeated_bytes).hexdigest()}
    (repeated_dir / "rig-package.json").write_text(json.dumps(repeated_manifest), encoding="utf-8")
    for name, data in expected_files.items():
        (repeated_dir / name).write_bytes(data)
    call("project_action", action="new", name="repeated-model", folder=str(directory / "repeated-model"))
    imported = call("import_asset_to_scene", path=str(repeated_file))
    assert imported["created_count"] == len(repeated_asset["timelines"]), imported
    roots = [t["save_id"] for t in imported["created_timelines"] if "parent_save_id" not in t]
    assert len(roots) == 2, roots
    group = call("create_object", type="folder", name="repeated-models")["save_id"]
    for model_root in roots:
        call("set_timeline_parent", save_id=model_root, parent_save_id=group)
    assert call("project_action", action="save")["saved"]
    exported = directory / "repeated-model-export" / "rig.miobject"
    result = call("export_rig", save_id=group, output_path=str(exported), include_resources=True)
    assert result["saved"] and result["resource_count"] == 2, result
    repeated_output = json.loads((exported.parent / "rig-package.json").read_bytes())
    assert len(repeated_output["resources"]) == 2
    assert len({entry["id"] for entry in repeated_output["resources"]}) == 2
    assert {entry["file"] for entry in repeated_output["resources"]} == {"fixture.mimodel"}
    assert set(repeated_output["files"]) == {"rig.miobject", *expected_files}
    print("rig native export, import remap, dependency rejection, texture/model package and save/reopen passed")
