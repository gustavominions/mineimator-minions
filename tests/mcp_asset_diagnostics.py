import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="asset diagnostics regression test for a disposable editor")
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


import struct
import wave
import zlib


def png(path, rgb):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xffffffff)
    raw = b"".join(b"\0" + bytes(rgb)*16 for _ in range(16))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB",16,16,8,2,0,0,0))
                     + chunk(b"IDAT",zlib.compress(raw)) + chunk(b"IEND",b""))


def pages(issues_only=False):
    offset = 0
    rows = []
    while True:
        result = call("get_asset_diagnostics", offset=offset, limit=1, issues_only=issues_only)
        page = result["page"]
        totals = result["page_counts"]
        assert page["offset"] == offset and page["limit"] == 1 and 0 <= page["scanned"] <= 1
        assert totals["ready"] + totals["not_ready"] == page["scanned"]
        assert result["count"] == len(result["resources"])
        assert totals["issues"] <= page["scanned"]
        rows.extend(result["resources"])
        next_offset = page["next_offset"]
        if next_offset is None:
            return rows
        assert next_offset == offset+1 and next_offset < page["total"]
        offset = next_offset


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-asset-diagnostics-") as tmp:
    root = Path(tmp)
    source = root/"source"
    source.mkdir()
    png(source/"diagnostic-color.png",(50,80,120))
    png(source/"diagnostic-normal.png",(128,128,255))
    with wave.open(str(source/"diagnostic-silence.wav"),"wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(16000)
        out.writeframes(b"\0"*3200)
    call("project_action",action="new",name="asset-report",folder=tmp)
    tex=call("import_asset",path=str(source/"diagnostic-color.png"),type="texture")["save_id"]
    normal=call("import_asset",path=str(source/"diagnostic-normal.png"),type="texture")["save_id"]
    snd=call("import_asset",path=str(source/"diagnostic-silence.wav"),type="audio")["save_id"]
    cube=call("create_object",type="cube",name="asset diagnostic")["save_id"]
    call("bind_resource",save_id=cube,resource_save_id=tex,slot="texture")
    call("bind_resource",save_id=cube,resource_save_id=normal,slot="normal")
    saved=call("project_action",action="save")
    persisted=json.loads(Path(saved["path"]).read_text())
    base=pages()
    byid={r["save_id"]:r for r in base}
    assert list(byid) == [r["id"] for r in persisted["resources"]]
    assert {tex,normal,snd} <= set(byid)
    for sid in (tex,normal,snd):
        assert byid[sid]["native_ready"] and byid[sid]["primary_file_status"]=="present" and not byid[sid]["has_issue"],byid[sid]
    before=call("get_app_state")
    legacy=call("list_resources")
    missing=Path(before["project_folder"])/byid[tex]["filename"]
    missing.resolve().relative_to(root.resolve())
    assert missing.is_file() and missing.resolve()!=(source/"diagnostic-color.png").resolve()
    moved=root/"relocated-disposable-copy.png"
    assert not moved.exists()
    missing.rename(moved)
    try:
        reported=pages()
        changed={r["save_id"]:r for r in reported}
        assert changed[tex]["primary_file_status"]=="missing" and changed[tex]["has_issue"]
        assert changed[tex]["native_ready"]==byid[tex]["native_ready"]
        assert changed[tex]["native_loaded"]==byid[tex]["native_loaded"]
        assert changed[normal]==byid[normal] and changed[snd]==byid[snd]
        assert pages(issues_only=True)==[r for r in reported if r["has_issue"]]
        assert call("get_app_state")==before and call("list_resources")==legacy
    finally:
        moved.rename(missing)
    assert pages()==base
    assert pages(issues_only=True)==[r for r in base if r["has_issue"]]
    for invalid in (
        {"offset":-1},{"offset":1.5},{"offset":"1"},{"offset":2147483648},
        {"limit":0},{"limit":257},{"limit":1.5},{"limit":True},
        {"issues_only":1},{"issues_only":None},{"unknown":True},
    ):
        call("get_asset_diagnostics",error=True,**invalid)
    beyond=call("get_asset_diagnostics",offset=2147483647,limit=256)
    assert beyond["count"]==0 and beyond["page"]["scanned"]==0 and beyond["page"]["next_offset"] is None
    assert call("get_app_state")==before and call("list_resources")==legacy
print("asset diagnostic bounded pages, missing source while native ready, restoration and read-only state passed")
