import argparse
import base64
import hashlib
import json
from pathlib import Path
import random
import socket
import struct
import tempfile
import time
import urllib.request
import zlib


LIMIT = 4 * 1024 * 1024


def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)


def noise_png(width, height):
    rng = random.Random(701)
    pixels = b"".join(b"\0" + rng.randbytes(width * 3) for _ in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(pixels, 1)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description="exercise complete preview replies with a slow local reader")
    parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
    opts = parser.parse_args()
    assert 1 <= opts.disposable_editor <= 65535
    url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    rid = time.monotonic_ns() % (1 << 40)

    def payload(name, /, **args):
        nonlocal rid
        rid += 1
        return {"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                "params": {"name": name, "arguments": args}}

    def ordinary(body, timeout=30):
        req = urllib.request.Request(url, json.dumps(body).encode(), headers={
            "Content-Type": "application/json", "Accept": "application/json"})
        with opener.open(req, timeout=timeout) as response:
            data = response.read()
        reply = json.loads(data)
        assert reply["id"] == body["id"] and "error" not in reply, reply
        return reply, len(data)

    def call(name, /, **args):
        reply, _ = ordinary(payload(name, **args))
        result = reply["result"]
        assert not result.get("isError"), result
        return json.loads(result["content"][0]["text"])

    def ping():
        nonlocal rid
        rid += 1
        reply, _ = ordinary({"jsonrpc": "2.0", "id": rid, "method": "ping"}, timeout=5)
        assert "result" in reply

    def image_digest(reply, width, height):
        result = reply["result"]
        assert not result.get("isError"), result
        image = base64.b64decode(result["content"][1]["data"], validate=True)
        assert image[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", image[16:24]) == (width, height)
        assert image.endswith(bytes.fromhex("0000000049454e44ae426082"))
        return hashlib.sha256(image).hexdigest()

    def slow(body):
        data = json.dumps(body).encode()
        header = (f"POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:{opts.disposable_editor}\r\n"
                  f"Content-Type: application/json\r\nAccept: application/json\r\n"
                  f"Content-Length: {len(data)}\r\nConnection: close\r\n\r\n").encode()
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 32768)
            sock.settimeout(15)
            sock.connect(("127.0.0.1", opts.disposable_editor))
            sock.sendall(header + data)
            buf = bytearray()
            while b"\r\n\r\n" not in buf:
                part = sock.recv(4096)
                assert part
                buf.extend(part)
                assert len(buf) < 64 * 1024
            head, rest = bytes(buf).split(b"\r\n\r\n", 1)
            lines = head.split(b"\r\n")
            assert lines[0] == b"HTTP/1.1 200 OK", head
            fields = dict(line.lower().split(b":", 1) for line in lines[1:])
            assert fields[b"connection"].strip() == b"close", fields
            length = int(fields[b"content-length"])
            assert 0 < length <= 128 * 1024 * 1024
            assert len(rest) < length
            start = time.perf_counter()
            ping()
            ping_ms = (time.perf_counter() - start) * 1000
            body_bytes = bytearray(rest)
            while len(body_bytes) < length:
                part = sock.recv(min(65536, length - len(body_bytes)))
                assert part, (len(body_bytes), length)
                body_bytes.extend(part)
            assert len(body_bytes) == length
            assert sock.recv(1) == b"", "response did not close"
        reply = json.loads(body_bytes)
        assert reply["id"] == body["id"] and "error" not in reply, reply
        return reply, length, ping_ms

    assert call("get_app_state")["assets_ready"]
    with tempfile.TemporaryDirectory(prefix="minions-transport-") as temp:
        root = Path(temp)
        call("project_action", action="new", name="transport-test", folder=str(root / "project"))
        camera = call("create_object", type="camera", name="camera")["save_id"]
        call("camera_look_at", save_id=camera, pos=[-100, 0, 50], target=[0, 0, 10])
        call("set_environment", sky_time=45, twilight=False, sky_clouds_show=False,
             ground_show=False, fog_show=False, sunlight_strength=0)
        texture = root / "noise.png"
        texture.write_bytes(noise_png(1280, 1024))
        resource = call("import_asset", path=str(texture), type="texture")
        saved = call("project_action", action="save")
        path = Path(saved["path"])
        document = json.loads(path.read_text())
        document["environment"].update(image_show=True, image=resource["save_id"],
                                       image_type="image", image_stretch=True)
        path.write_text(json.dumps(document))
        assert call("project_action", action="open", path=str(path))["loaded"]
        before = call("get_app_state")
        results = []
        for width, height, large in ((960, 768, False), (1280, 1024, True)):
            args = dict(camera_save_id=camera, renderer="quick", width=width, height=height, frame=0)
            fast_request = payload("render_camera_frame", **args)
            normal, normal_size = ordinary(fast_request)
            slow_request = payload("render_camera_frame", **args)
            reply, size, ping_ms = slow(slow_request)
            expected = image_digest(normal, width, height)
            assert image_digest(reply, width, height) == expected
            assert call("get_app_state") == before
            if large:
                assert size > LIMIT and normal_size > LIMIT, (size, normal_size)
            else:
                assert size + 512 <= LIMIT and normal_size + 512 <= LIMIT, (size, normal_size)
            results.append({"width": width, "height": height, "large": large,
                            "normal_id": fast_request["id"], "slow_id": slow_request["id"],
                            "body_bytes": size, "normal_body_bytes": normal_size,
                            "png_sha256": expected, "ping_while_unread_ms": ping_ms})
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
