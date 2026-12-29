import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import tempfile
import time
import urllib.request
import zlib

from native_editor_smoke import health, wait_ready


def rgba_digest(path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    offset = 8
    compressed = bytearray()
    header = None
    ended = False
    while offset + 12 <= len(data):
        n = struct.unpack_from(">I", data, offset)[0]
        tag = data[offset + 4:offset + 8]
        chunk = data[offset + 8:offset + 8 + n]
        assert len(chunk) == n
        assert zlib.crc32(tag + chunk) == struct.unpack_from(">I", data, offset + 8 + n)[0]
        offset += n + 12
        if tag == b"IHDR":
            header = struct.unpack(">IIBBBBB", chunk)
        elif tag == b"IDAT":
            compressed.extend(chunk)
        elif tag == b"IEND":
            ended = True
            break
    assert ended and header is not None
    width, height, bits, color, compression, filtering, interlace = header
    assert (width, height) == (240, 180), header
    assert bits == 8 and color in (2, 6) and (compression, filtering, interlace) == (0, 0, 0), header
    channels = 3 if color == 2 else 4
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    prior = bytearray(stride)
    rgba = bytearray()
    for y in range(height):
        start = y * (stride + 1)
        method = raw[start]
        assert method <= 4
        row = bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            left = row[x - channels] if x >= channels else 0
            above = prior[x]
            corner = prior[x - channels] if x >= channels else 0
            if method == 1:
                add = left
            elif method == 2:
                add = above
            elif method == 3:
                add = (left + above) // 2
            elif method == 4:
                p = left + above - corner
                a, b, c = abs(p - left), abs(p - above), abs(p - corner)
                add = left if a <= b and a <= c else above if b <= c else corner
            else:
                add = 0
            row[x] = (row[x] + add) & 255
        if channels == 4:
            rgba.extend(row)
        else:
            for x in range(0, len(row), 3):
                rgba.extend(row[x:x + 3])
                rgba.append(255)
        prior = row
    return {"file_sha256": hashlib.sha256(data).hexdigest(),
            "rgba_sha256": hashlib.sha256(rgba).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description="diagnostic-only native GL thumbnail timing")
    parser.add_argument("--disposable-editor", required=True, type=Path)
    opts = parser.parse_args()
    app = opts.disposable_editor.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="minions-native-thumbnail-") as tmp:
        root = Path(tmp)
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        url = f"http://127.0.0.1:{port}"
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        env = os.environ.copy()
        env.pop("MINEIMATOR_MCP_TOKEN", None)
        env.update({"NO_PROXY": "127.0.0.1,localhost", "no_proxy": "127.0.0.1,localhost",
                    "ALSOFT_DRIVERS": "null", "MINEIMATOR_TRACE_STARTUP": "1"})
        for var in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA",
                    "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"):
            folder = root / var.lower()
            folder.mkdir()
            env[var] = str(folder)
        log = root / "editor.log"
        deadline = time.monotonic() + 600
        result = []
        request_id = 0
        with log.open("wb") as output:
            proc = subprocess.Popen(
                [str(app), "--gfx", "gl", "--mcp-port", str(port), "--verbose-logs"],
                cwd=app.parent, env=env, stdout=output, stderr=subprocess.STDOUT)
            try:
                def remaining(cap):
                    left = deadline - time.monotonic()
                    assert left > 0, "diagnostic overall deadline"
                    assert proc.poll() is None, proc.returncode
                    return min(cap, left)

                def call(name, **arguments):
                    nonlocal request_id
                    request_id += 1
                    req = urllib.request.Request(url + "/mcp", data=json.dumps({
                        "jsonrpc": "2.0", "id": request_id, "method": "tools/call",
                        "params": {"name": name, "arguments": arguments}
                    }).encode(), headers={"Content-Type": "application/json",
                                          "Accept": "application/json"})
                    with opener.open(req, timeout=remaining(30)) as response:
                        reply = json.load(response)
                    assert "error" not in reply and reply["id"] == request_id, reply
                    value = reply["result"]
                    assert not value.get("isError"), value
                    return json.loads(value["content"][0]["text"])

                def wait_recent(number, need_draw=False):
                    pattern = re.compile(r"startup recent " + str(number) +
                                         r" ([0-9.]+) ms (.+)")
                    stop = time.monotonic() + remaining(180)
                    while time.monotonic() < stop:
                        remaining(1)
                        source = log.read_text(errors="replace")
                        matches = list(pattern.finditer(source))
                        phases = {m.group(2): float(m.group(1)) for m in matches}
                        done = matches and matches[-1].group(2) == "recent_save end"
                        if done and (not need_draw or re.search(
                                r"startup frame \d+ [0-9.]+ ms frame return",
                                source[matches[-1].end():])):
                            return {"render_low_ms": phases["render_low end"] - phases["render_low begin"],
                                    "recent_total_ms": phases["recent_save end"] - phases["begin"]}
                        time.sleep(0.25)
                    raise TimeoutError(f"recent thumbnail {number} did not finish")

                def responsive():
                    value = health(opener, url, timeout=remaining(10))
                    assert value["ok"] is True and value["assets_ready"] is True, value
                    assert value["window_state"] == "" and value["port"] == port, value

                def snapshot():
                    state = call("get_app_state")
                    assert state["assets_ready"] and not state["timeline_playing"]
                    assert state["window_state"] == ""
                    return state, call("get_environment")

                def normalized(state):
                    return {k: v for k, v in state.items()
                            if k not in ("project_folder", "project_file", "project_name")}

                wait_ready(proc, opener, url, port, timeout=remaining(240), health_timeout=10)
                cold = wait_recent(1, need_draw=True)
                responsive()
                cold_state, cold_env = snapshot()
                cold.update(rgba_digest(Path(cold_state["project_folder"]) / "thumbnail.png"))
                result.append({"label": "process-cold", **cold})
                print(json.dumps(result[-1]), flush=True)

                warm = []
                for i in range(2):
                    folder = root / f"warm-{i}"
                    assert not folder.exists()
                    created = call("project_action", action="new",
                                   name="thumbnail-diagnostic", folder=str(folder))
                    assert Path(created["project_folder"]).resolve() == folder.resolve()
                    assert created["project_name"] == "thumbnail-diagnostic"
                    saved = call("project_action", action="save")
                    assert saved["saved"] is True, saved
                    assert Path(saved["path"]).resolve() == (folder / "thumbnail-diagnostic.miproject").resolve()
                    timing = wait_recent(i + 2)
                    responsive()
                    state, environment = snapshot()
                    assert state["project_changed"] is False
                    assert Path(state["project_folder"]).resolve() == folder.resolve()
                    assert state["project_name"] == "thumbnail-diagnostic"
                    assert state["timeline_count"] == created["timeline_count"]
                    image = rgba_digest(folder / "thumbnail.png")
                    result.append({"label": f"warm-{i}", **timing, **image})
                    print(json.dumps(result[-1]), flush=True)
                    warm.append((normalized(state), environment, image["rgba_sha256"]))
                assert warm[0] == warm[1], "warm projects differ in scene state or decoded pixels"
                equivalent = (normalized(cold_state), cold_env, cold["rgba_sha256"]) == warm[0]
                print(json.dumps({"label": "comparison", "cold_scene_and_pixels_equal": equivalent,
                                  "warm_scene_and_pixels_equal": True, "process_cold": result[0],
                                  "warm": result[1:]}, indent=2), flush=True)
                assert equivalent, "startup dev project differs from explicit warm projects; no cold/warm speed claim"
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=15)
                output.flush()
                for line in log.read_text(errors="replace").splitlines():
                    if line.startswith(("startup recent ", "startup render_low ", "startup frame ")):
                        print(line, flush=True)


if __name__ == "__main__":
    main()
