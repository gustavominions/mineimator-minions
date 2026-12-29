import argparse
import json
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
    if error:
        return result
    return json.loads(result["content"][0]["text"])


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)


def texture():
    pixels = b"".join(b"\0" + b"".join(bytes((x * 16, y * 16, 127, 255)) for x in range(16)) for y in range(16))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


def wait_pack(sid):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        app = call("get_app_state")
        if app["assets_ready"] and not app["window_state"]:
            entries = [x for x in call("list_resources")["resources"] if x["save_id"] == sid]
            if len(entries) == 1 and entries[0]["ready"]:
                return entries[0]
        time.sleep(0.25)
    raise AssertionError("resource pack did not become ready")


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
    wait_pack(sid)
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    original = scene.read_bytes()
    local = project / filename
    assert local.read_bytes() == pack_bytes

    # Current Linux editor QA isolates HOME for the process and test.
    shared = Path.home() / "Mine-imator" / "Packs" / filename
    assert shared.read_bytes() == pack_bytes

    clone = root / "local-copy"
    result = call("project_action", action="save_as", name="local-copy", folder=str(clone))
    clone_project = Path(result["path"])
    assert result["saved"] and (clone / filename).read_bytes() == pack_bytes
    assert scene.read_bytes() == original and local.read_bytes() == pack_bytes
    assert shared.read_bytes() == pack_bytes and pack.read_bytes() == pack_bytes
    assert call("project_action", action="open", path=str(clone_project))["loaded"]
    wait_pack(sid)

    # A project containing only a reference to the global cache is permitted by native pack loading.
    assert call("project_action", action="open", path=str(scene))["loaded"]
    wait_pack(sid)
    aside = root / "local-pack-copy"
    local.rename(aside)
    try:
        cache_clone = root / "cache-copy"
        result = call("project_action", action="save_as", name="cache-copy", folder=str(cache_clone))
        assert result["saved"] and (cache_clone / filename).read_bytes() == pack_bytes
        assert not local.exists() and scene.read_bytes() == original
        assert shared.read_bytes() == pack_bytes
        assert call("project_action", action="open", path=result["path"])["loaded"]
        wait_pack(sid)
    finally:
        aside.rename(local)
    assert local.read_bytes() == pack_bytes and pack.read_bytes() == pack_bytes
    print("project-local and shared-cache resource pack Save As verified")
