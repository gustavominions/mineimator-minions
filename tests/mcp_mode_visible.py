import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request


def main():
    parser = argparse.ArgumentParser(description="check per-renderer visibility in camera previews")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    opts = parser.parse_args()
    assert 1 <= opts.disposable_editor <= 65535
    url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    rid = 0

    def request(calls, batch=False):
        nonlocal rid
        payload = []
        for name, args in calls:
            rid += 1
            payload.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                            "params": {"name": name, "arguments": args}})

        def send(body):
            req = urllib.request.Request(url, json.dumps(body).encode(), headers={
                "Content-Type": "application/json", "Accept": "application/json"})
            with opener.open(req, timeout=180) as response:
                return json.load(response)

        replies = send(payload) if batch else [send(entry) for entry in payload]
        by_id = {r["id"]: r for r in replies}
        assert len(by_id) == len(payload) == len(replies)
        results = []
        for entry in payload:
            reply = by_id[entry["id"]]
            assert "error" not in reply, reply
            result = reply["result"]
            assert not result.get("isError", False), result
            results.append(result)
        return results

    def call(name, /, **args):
        return json.loads(request([(name, args)])[0]["content"][0]["text"])

    def digest(result):
        meta = json.loads(result["content"][0]["text"])
        assert meta["frame"] == 0
        image = base64.b64decode(result["content"][1]["data"], validate=True)
        assert image[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", image[16:24]) == (320, 180)
        return hashlib.sha256(image).hexdigest()

    assert call("get_app_state")["assets_ready"]
    renderers = ("quick", "standard", "realistic")
    with tempfile.TemporaryDirectory(prefix="minions-mode-visible-") as tmp:
        root = Path(tmp)
        call("project_action", action="new", name="mode-visible", folder=str(root))
        camera = call("create_object", type="camera", name="camera")["save_id"]
        cube = call("create_object", type="cube", name="cube", values={
            "POS_Z": 8, "SCA_X": 3, "SCA_Y": 3, "SCA_Z": 3, "RGB_MUL": "#E03020",
        })["save_id"]
        call("camera_look_at", save_id=camera, pos=[-100, 0, 50], target=[0, 0, 10])
        call("set_environment", sky_time=45, twilight=False, sky_clouds_show=False,
             ground_show=False, fog_show=False)
        call("set_playback", marker=0, playing=False)
        saved = call("project_action", action="save")
        original = Path(saved["path"]).read_text(encoding="utf-8")

        def test_mask(label, mask):
            document = json.loads(original)
            entry = next(tl for tl in document["timelines"] if tl["id"] == cube)
            entry["mode_visible"] = mask
            path = root / f"{label}.miproject"
            path.write_text(json.dumps(document), encoding="utf-8")
            assert call("project_action", action="open", path=str(path))["loaded"]
            assert call("project_action", action="save")["saved"]
            roundtrip = json.loads(path.read_text(encoding="utf-8"))
            entry = next(tl for tl in roundtrip["timelines"] if tl["id"] == cube)
            assert [bool(x) for x in entry["mode_visible"]] == [bool(x) for x in mask], entry
            before = call("get_app_state")
            timelines = [call("get_timeline", save_id=sid) for sid in (camera, cube)]
            calls = [("render_camera_frame", dict(camera_save_id=camera, renderer=renderer,
                      width=320, height=180, samples=2, frame=0, remove_background=True))
                     for renderer in renderers]
            single = list(map(digest, request(calls)))
            assert call("get_app_state") == before
            assert [call("get_timeline", save_id=sid) for sid in (camera, cube)] == timelines
            batch = list(map(digest, request(calls, batch=True)))
            assert call("get_app_state") == before
            assert [call("get_timeline", save_id=sid) for sid in (camera, cube)] == timelines
            assert single == batch, (label, single, batch)
            return dict(zip(renderers, single))

        shown = test_mask("shown", [1, 1, 1])
        hidden = test_mask("hidden", [0, 0, 0])
        assert all(shown[r] != hidden[r] for r in renderers), (shown, hidden)
        selective = {}
        for index, renderer in enumerate(renderers):
            mask = [int(i == index) for i in range(3)]
            actual = test_mask(renderer, mask)
            expected = {r: shown[r] if r == renderer else hidden[r] for r in renderers}
            assert actual == expected, (renderer, actual, expected)
            selective[renderer] = actual
        print(json.dumps({"shown": shown, "hidden": hidden, "selective": selective}, indent=2))


if __name__ == "__main__":
    main()
