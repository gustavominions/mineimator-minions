import argparse
import json
import os
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib
import uuid
import zipfile


parser = argparse.ArgumentParser(description="resource persistence regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--packs-directory", type=Path)
parser.add_argument("--legacy-fixture-directory", type=Path)
opts = parser.parse_args()
if os.name == "nt" and opts.packs_directory is None:
    parser.error("--packs-directory is required on Windows")
packs_directory = opts.packs_directory or Path.home() / "Mine-imator" / "Packs"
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
    if error:
        return result
    return json.loads(result["content"][0]["text"])


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)


def texture(blue=127):
    pixels = b"".join(b"\0" + b"".join(bytes((x * 16, y * 16, blue, 255)) for x in range(16)) for y in range(16))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


def serialized_pack(path, filename):
    document = json.loads(path.read_text(encoding="utf-8"))
    matches = [x for x in document["resources"] if x["filename"] == filename]
    assert len(matches) == 1, (str(path), matches)
    return matches[0]


def wait_pack(stage, filename, expected_id, project, type_id=None, exact_id=False):
    deadline = time.monotonic() + 120
    previous = None
    while time.monotonic() < deadline:
        app = call("get_app_state")
        entries = call("list_resources")["resources"] if app["assets_ready"] else []
        state = {
            "stage": stage,
            "assets_ready": app["assets_ready"],
            "window_state": app["window_state"],
            "project_file": app["project_file"],
            "resources": entries,
        }
        if state != previous:
            print(json.dumps(state, sort_keys=True), flush=True)
            previous = state
        matches = [x for x in entries if x["filename"] == filename]
        if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve() == project.resolve():
            assert len(matches) == 1, state
            resource = matches[0]
            if type_id is not None:
                assert resource["type_id"] == type_id, state
            if resource["save_id"] != expected_id:
                assert not exact_id, (expected_id, state)
                print(f"{stage}: native loader remapped {expected_id} to {resource['save_id']}", flush=True)
            if resource["ready"]:
                return resource
        time.sleep(0.25)
    raise AssertionError(("resource pack did not become ready", previous))


def wait_thumbnail(project, previous=None):
    thumbnail = project.parent / "thumbnail.png"
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        try:
            stat = thumbnail.stat()
        except FileNotFoundError:
            time.sleep(0.05)
            continue
        stamp = (stat.st_mtime_ns, stat.st_size)
        if stat.st_size > 0 and stamp != previous:
            app = call("get_app_state")
            assert Path(app["project_file"]).resolve() == project.resolve(), app
            try:
                current = thumbnail.stat()
            except FileNotFoundError:
                time.sleep(0.05)
                continue
            if (current.st_mtime_ns, current.st_size) == stamp:
                return stamp
        time.sleep(0.05)
    raise AssertionError(("recent project thumbnail did not finish", str(thumbnail), previous))


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-pack-") as tmp:
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="pack-test", folder=str(project))
    pack = root / ("fixture-" + uuid.uuid4().hex + ".zip")
    with zipfile.ZipFile(pack, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta", json.dumps({"pack": {"pack_format": 5, "description": "disposable fixture"}}))
        archive.writestr("assets/minecraft/textures/block/stone.png", texture())
    pack_bytes = pack.read_bytes()
    resource = call("import_asset", path=str(pack), type="pack")
    sid = resource["save_id"]
    filename = resource["filename"]
    imported = wait_pack("import", filename, sid, project / "pack-test.miproject", exact_id=True)
    type_id = imported["type_id"]
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    original = scene.read_bytes()
    original_entry = serialized_pack(scene, filename)
    assert original_entry["id"] == sid, original_entry
    local = project / filename
    assert local.read_bytes() == pack_bytes

    shared = packs_directory / filename
    assert shared.read_bytes() == pack_bytes

    clone = root / "local-copy"
    result = call("project_action", action="save_as", name="local-copy", folder=str(clone))
    clone_project = Path(result["path"])
    assert result["saved"] and (clone / filename).read_bytes() == pack_bytes
    assert scene.read_bytes() == original and local.read_bytes() == pack_bytes
    assert shared.read_bytes() == pack_bytes and pack.read_bytes() == pack_bytes
    clone_entry = serialized_pack(clone_project, filename)
    assert clone_entry == original_entry, (clone_entry, original_entry)
    assert call("project_action", action="open", path=str(clone_project))["loaded"]
    wait_pack("reopen local copy", filename, sid, clone_project, type_id)

    # A project containing only a reference to the global cache is permitted by native pack loading.
    assert call("project_action", action="open", path=str(scene))["loaded"]
    reopened = wait_pack("reopen original", filename, sid, scene, type_id)
    aside = root / "local-pack-copy"
    local.rename(aside)
    try:
        cache_clone = root / "cache-copy"
        result = call("project_action", action="save_as", name="cache-copy", folder=str(cache_clone))
        assert result["saved"] and (cache_clone / filename).read_bytes() == pack_bytes
        assert not local.exists() and scene.read_bytes() == original
        assert shared.read_bytes() == pack_bytes
        cache_project = Path(result["path"])
        cache_entry = serialized_pack(cache_project, filename)
        assert cache_entry["id"] == reopened["save_id"], (cache_entry, reopened)
        assert cache_entry["type"] == original_entry["type"], cache_entry
        thumbnail_stamp = wait_thumbnail(cache_project)
        assert call("project_action", action="open", path=str(cache_project))["loaded"]
        wait_pack("reopen cache copy", filename, cache_entry["id"], cache_project, type_id)
        wait_thumbnail(cache_project, thumbnail_stamp)
    finally:
        aside.rename(local)
    assert local.read_bytes() == pack_bytes and pack.read_bytes() == pack_bytes
    other_source = root / "distinct"
    other_source.mkdir()
    other_pack = other_source / pack.name
    with zipfile.ZipFile(other_pack, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta", json.dumps({"pack": {"pack_format": 5, "description": "different fixture"}}))
        archive.writestr("assets/minecraft/textures/block/stone.png", texture(31))
    other_bytes = other_pack.read_bytes()
    assert other_bytes != pack_bytes
    occupied = packs_directory / (pack.stem + " (2)" + pack.suffix)
    assert not occupied.exists()
    occupied.write_bytes(b"unrelated cache entry")
    second = root / "other-project"
    call("project_action", action="new", name="other-project", folder=str(second))
    entries = call("list_resources")["resources"]
    call("import_asset", path=str(other_source / "missing.zip"), type="pack", error=True)
    assert call("list_resources")["resources"] == entries
    assert shared.read_bytes() == pack_bytes
    imported2 = call("import_asset", path=str(other_pack), type="pack")
    filename2 = imported2["filename"]
    sid2 = imported2["save_id"]
    assert filename2 != filename and filename2 != occupied.name
    shared2 = packs_directory / filename2
    wait_pack("distinct import", filename2, sid2, second / "other-project.miproject", type_id, exact_id=True)
    saved2 = call("project_action", action="save")
    scene2 = Path(saved2["path"])
    entry2 = serialized_pack(scene2, filename2)
    assert entry2["id"] == sid2
    assert (scene2.parent / filename2).read_bytes() == other_bytes
    assert shared2.read_bytes() == other_bytes
    assert shared.read_bytes() == local.read_bytes() == pack_bytes
    assert scene.read_bytes() == original
    assert occupied.read_bytes() == b"unrelated cache entry"

    clone2 = root / "other-copy"
    result = call("project_action", action="save_as", name="other-copy", folder=str(clone2))
    scene_clone2 = Path(result["path"])
    assert result["saved"] and (clone2 / filename2).read_bytes() == other_bytes
    assert serialized_pack(scene_clone2, filename2) == entry2
    assert call("project_action", action="open", path=str(scene_clone2))["loaded"]
    wait_pack("reopen distinct copy", filename2, sid2, scene_clone2, type_id)
    assert call("project_action", action="open", path=str(scene2))["loaded"]
    loaded2 = wait_pack("reopen distinct original", filename2, sid2, scene2, type_id)
    local2 = scene2.parent / filename2
    aside2 = root / "distinct-local-copy"
    local2.rename(aside2)
    try:
        result = call("project_action", action="save_as", name="other-cache-copy", folder=str(root / "other-cache-copy"))
        cache2 = Path(result["path"])
        assert result["saved"] and (cache2.parent / filename2).read_bytes() == other_bytes
        assert serialized_pack(cache2, filename2)["id"] == loaded2["save_id"]
        assert not local2.exists()
    finally:
        aside2.rename(local2)

    assert call("project_action", action="open", path=str(scene))["loaded"]
    wait_pack("reopen first after distinct import", filename, sid, scene, type_id)
    assert shared.read_bytes() == local.read_bytes() == pack_bytes
    assert shared2.read_bytes() == local2.read_bytes() == other_bytes
    assert occupied.read_bytes() == b"unrelated cache entry"

    reused = root / "reuse-project"
    call("project_action", action="new", name="reuse-project", folder=str(reused))
    reuse = call("import_asset", path=str(pack), type="pack")
    assert reuse["filename"] == filename, reuse
    wait_pack("reuse identical bytes", filename, reuse["save_id"], reused / "reuse-project.miproject", type_id, exact_id=True)
    saved_reuse = call("project_action", action="save")
    assert serialized_pack(Path(saved_reuse["path"]), filename)["id"] == reuse["save_id"]
    assert shared.read_bytes() == pack_bytes and shared2.read_bytes() == other_bytes

    if opts.legacy_fixture_directory:
        fixture = opts.legacy_fixture_directory
        fixture.mkdir(parents=True, exist_ok=False)
        created = call("create_object", type="block", block_name="stone", name="legacy pack block")
        saved_fixture = Path(call("project_action", action="save")["path"])
        document = json.loads(saved_fixture.read_text(encoding="utf-8"))
        blocks = [t for t in document["timelines"] if t["id"] == created["save_id"]]
        assert len(blocks) == 1 and isinstance(blocks[0].get("block"), dict), (created, blocks, document["timelines"])
        assert "tex" in blocks[0]["block"], blocks[0]
        blocks[0]["block"]["tex"] = reuse["save_id"]
        name = "legacy-" + uuid.uuid4().hex + ".zip"
        large_name = "legacy-large-" + uuid.uuid4().hex + ".zip"
        (fixture / "names.txt").write_text(name + "\n" + large_name + "\n", encoding="utf-8")
        (fixture / "expected-shared.zip").write_bytes(pack_bytes)
        (fixture / "expected-local.zip").write_bytes(other_bytes)
        large = fixture / "expected-large.zip"
        with zipfile.ZipFile(large, "w", compression=zipfile.ZIP_STORED) as archive:
            archive.writestr("pack.mcmeta", json.dumps({"pack": {"pack_format": 5, "description": "large disposable fixture"}}))
            archive.writestr("assets/minecraft/textures/block/stone.png", texture(241))
            width, height = 4096, 3328
            scanline = b"\0" + bytes((18, 32, 64, 255)) * width
            png = (b"\x89PNG\r\n\x1a\n" +
                   chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
                   chunk(b"IDAT", zlib.compress(scanline * height, level=0)) + chunk(b"IEND", b""))
            archive.writestr("assets/fixture/textures/large.png", png)
        assert large.stat().st_size > 50 * 1024 * 1024
        assert zipfile.is_zipfile(large)
        assert not (packs_directory / name).exists()
        assert not (packs_directory / large_name).exists()
        (packs_directory / name).write_bytes(pack_bytes)
        import shutil
        shutil.copyfile(large, packs_directory / large_name)
        for folder, filename, source in (
            ("legacy-cache", name, None),
            ("legacy-local", name, fixture / "expected-local.zip"),
            ("legacy-large", name, large),
            ("large-cache", large_name, None),
        ):
            directory = fixture / folder
            directory.mkdir()
            resource = next(r for r in document["resources"] if r["id"] == reuse["save_id"])
            resource["filename"] = filename
            (directory / "scene.miproject").write_text(json.dumps(document), encoding="utf-8")
            if source:
                shutil.copyfile(source, directory / filename)
        print("native legacy pack Save As fixtures generated", flush=True)

    cleared = call("project_action", action="new", name="pack-teardown")
    assert cleared["assets_ready"] and not cleared["window_state"], cleared
    assert not cleared["project_file"] and not cleared["project_folder"], cleared
    resources = call("list_resources")["resources"]
    assert len(resources) == 1 and resources[0]["save_id"] == "minecraft", resources
    shared.unlink()
    shared2.unlink()
    occupied.unlink()
    print("project-local and shared-cache resource pack Save As and collision isolation verified; fixture released")
