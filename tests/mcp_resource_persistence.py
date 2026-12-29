import argparse
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib


parser = argparse.ArgumentParser(description="resource persistence regression test for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, **args):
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
    assert not result.get("isError", False), (name, args, result)
    return json.loads(result["content"][0]["text"])


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)


def texture():
    pixels = b"".join(b"\0" + b"".join(bytes((x * 16, y * 16, 127, 255)) for x in range(16)) for y in range(16))
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-resource-") as tmp:
    root = Path(tmp)
    project = root / "project"
    call("project_action", action="new", name="resource-test", folder=str(project))
    saved = call("project_action", action="save")
    scene = Path(saved["path"])
    assert saved["saved"] and not call("get_app_state")["project_changed"]

    external = root / "source.png"
    png = texture()
    external.write_bytes(png)
    resource = call("import_asset", path=str(external), type="texture")
    sid = resource["save_id"]
    copied = project / resource["filename"]
    assert copied.read_bytes() == png
    assert call("get_app_state")["project_changed"], "imported texture did not mark project dirty"
    assert any(x["save_id"] == sid for x in call("list_resources")["resources"])

    saved = call("project_action", action="save")
    assert saved["saved"] and not call("get_app_state")["project_changed"]
    document = json.loads(scene.read_text(encoding="utf-8"))
    matches = [x for x in document["resources"] if x["id"] == sid]
    assert len(matches) == 1 and matches[0]["filename"] == resource["filename"], matches
    assert call("project_action", action="open", path=str(scene))["loaded"]
    entries = [x for x in call("list_resources")["resources"] if x["save_id"] == sid]
    assert len(entries) == 1 and entries[0]["filename"] == resource["filename"], entries
    assert copied.read_bytes() == png
    print("asset import, project dirty state, and resource round-trip verified")
