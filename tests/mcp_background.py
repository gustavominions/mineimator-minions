import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

from png_corner import png_corner


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)


def solid_png(color):
    pixels = (b"\0" + bytes(color) * 16) * 16
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description="compare opaque, transparent, image and twilight backgrounds")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    opts = parser.parse_args()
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

    assert call("get_app_state")["assets_ready"]
    with tempfile.TemporaryDirectory(prefix="minions-background-") as tmp:
        root = Path(tmp)
        project = root / "project"
        call("project_action", action="new", name="background-test", folder=str(project))
        camera = call("create_object", type="camera", name="camera")["save_id"]
        call("camera_look_at", save_id=camera, pos=[-100, 0, 50], target=[0, 0, 10])
        call("create_object", type="cube", name="cube", values={"POS_Z": 8})
        call("set_environment", sky_time=45, sky_rotation=90, sky_color="#81ACFF",
             sunlight_strength=0, sunlight_color="#000000", sky_clouds_show=False,
             ground_show=False, fog_show=False, twilight=False, brightness=1)
        call("set_playback", marker=0)
        call("project_action", action="save")

        def compare(renderer, expected=None):
            state = call("get_app_state")
            frames = [("render_camera_frame", dict(camera_save_id=camera, renderer=renderer,
                       width=320, height=180, samples=2, frame=0, remove_background=transparent))
                      for transparent in (False, False, True, False)]

            def inspect(result):
                png = base64.b64decode(result["content"][1]["data"], validate=True)
                return hashlib.sha256(png).hexdigest(), png_corner(png)

            single = list(map(inspect, request(frames)))
            assert call("get_app_state") == state
            batch = list(map(inspect, request(frames, batch=True)))
            assert call("get_app_state") == state
            assert single == batch, (renderer, single, batch)
            assert single[0] == single[1] == single[3], (renderer, single)
            assert single[2][1][3] == 0, (renderer, single)
            assert single[0][1][3] == 255, (renderer, single)
            if expected is not None:
                assert single[0][1] == expected, (renderer, single)
            return single[0]

        for renderer in ("quick", "standard"):
            compare(renderer, (129, 172, 255, 255))

        call("set_environment", sky_time=90, twilight=False)
        before = {renderer: compare(renderer) for renderer in ("quick", "standard")}
        call("set_environment", twilight=True)
        after = {renderer: compare(renderer) for renderer in ("quick", "standard")}
        for renderer in before:
            assert before[renderer][1] != after[renderer][1], (renderer, before, after)

        call("set_environment", sky_time=45, twilight=False)
        color = (23, 197, 71, 255)
        texture = root / "background.png"
        texture.write_bytes(solid_png(color))
        resource = call("import_asset", path=str(texture), type="texture")
        saved = call("project_action", action="save")
        path = Path(saved["path"])
        document = json.loads(path.read_text(encoding="utf-8"))
        document["environment"].update(image_show=True, image=resource["save_id"],
                                       image_type="image", image_stretch=True)
        path.write_text(json.dumps(document), encoding="utf-8")
        assert call("project_action", action="open", path=str(path))["loaded"]
        compare("quick", color)
        compare("standard")

    print("opaque, transparent, twilight and background image single/batch PNG parity verified")


if __name__ == "__main__":
    main()
