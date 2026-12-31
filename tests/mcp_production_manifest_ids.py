import argparse
import json
import tempfile
import urllib.request
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--baseline", action="store_true")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0

def call(tool, *, error=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call", "params": {"name": tool, "arguments": args}}).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        result = json.load(resp)["result"]
    assert bool(result.get("isError")) == error, (tool, result)
    return result["content"][0]["text"] if error else json.loads(result["content"][0]["text"])

with tempfile.TemporaryDirectory(prefix="minions-manifest-id-") as tmp:
    call("project_action", action="new", name="manifest", folder=str(Path(tmp) / "project"))
    call("production_manifest", action="add_shot", shot={"id": "first", "frame_start": 0, "frame_end": 8, "review_status": "draft"})
    call("production_manifest", action="update_shot_status", shot_id="first", review_status="approved")
    before = call("production_manifest", action="get")
    path = Path(before["path"])
    original = path.read_bytes()
    padded = {"id": " second ", "frame_start": 8, "frame_end": 16, "review_status": "draft"}
    if opts.baseline:
        call("production_manifest", action="add_shot", shot=padded)
        assert call("production_manifest", action="get")["manifest"]["shots"][-1]["id"] == " second "
        assert "Shot not found: second" in call("production_manifest", action="update_shot_status", shot_id="second", review_status="approved", error=True)
        print("native production manifest padded id stored but unreachable confirmed")
    else:
        assert "surrounding whitespace" in call("production_manifest", action="add_shot", shot=padded, error=True)
        assert path.read_bytes() == original
        assert call("production_manifest", action="get") == before
        manifest = before["manifest"]
        manifest["shots"].append(padded)
        assert "surrounding whitespace" in call("production_manifest", action="set", manifest=manifest, error=True)
        assert path.read_bytes() == original
        call("production_manifest", action="add_shot", shot={**padded, "id": "second"})
        call("production_manifest", action="update_shot_status", shot_id="second", review_status="approved")
        shots = call("production_manifest", action="get")["manifest"]["shots"]
        assert [s["id"] for s in shots] == ["first", "second"] and all(s["review_status"] == "approved" for s in shots)
        print("native production manifest canonical ids remain reachable and rejection preserves exact bytes")
