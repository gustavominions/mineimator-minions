import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="limited native scene render and persistence probe")
parser.add_argument("--disposable-editor", type=int, required=True)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **arguments):
    global rid
    rid += 1
    label = name + (":" + arguments["action"] if "action" in arguments else "")
    started = time.monotonic()
    print(f"limited native RPC {rid} {label} begin {started:.6f}", flush=True)
    request = urllib.request.Request(
        url, data=json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                              "params": {"name": name, "arguments": arguments}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=120 if name == "render_camera_frame" else 30) as response:
        reply = json.load(response)
    assert "error" not in reply and reply["id"] == rid, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    print(f"limited native RPC {rid} {label} ok {time.monotonic()-started:.3f}s", flush=True)
    return result if raw else json.loads(result["content"][0]["text"])

def pixels(data):
    assert data.startswith(b"\x89PNG\r\n\x1a\n")
    pos = 8
    header = None
    compressed = bytearray()
    ended = False
    while pos + 12 <= len(data):
        size, kind = struct.unpack_from(">I4s", data, pos)
        block = data[pos+8:pos+8+size]
        crc, = struct.unpack_from(">I", data, pos+8+size)
        assert zlib.crc32(kind+block) & 0xffffffff == crc
        pos += size+12
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", block)
        elif kind == b"IDAT":
            compressed += block
        elif kind == b"IEND":
            ended = True
            break
    assert pos == len(data) and ended and header is not None
    width,height,depth,color,compression,filtering,interlace = header
    assert (width,height,depth,compression,filtering,interlace) == (64,64,8,0,0,0), header
    channels = {0:1,2:3,3:1,4:2,6:4}[color]
    decoded = zlib.decompress(compressed)
    assert len(decoded) == height*(width*channels+1)
    return header,decoded

def preview(camera, path):
    result = call("render_camera_frame", camera_save_id=camera, width=64, height=64,
                  renderer="quick", frame=0, remove_background=True, save_path=str(path), raw=True)
    data = base64.b64decode(result["content"][1]["data"], validate=True)
    assert data == path.read_bytes()
    signature = pixels(data)
    print("limited native 64x64 preview sha256", hashlib.sha256(data).hexdigest(), flush=True)
    return data, signature

state = call("get_app_state")
assert state["assets_ready"] and not state["window_state"], state
with tempfile.TemporaryDirectory(prefix="limited-native-preview-") as tmp:
    root = Path(tmp)
    camera = call("create_object", type="camera", name="probe-camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[0,-180,0], target=[0,0,0])
    call("set_environment", ground_show=False, sky_clouds_show=False)
    call("set_playback", marker=0, playing=False)
    empty, empty_pixels = preview(camera, root/"empty.png")
    cube = call("create_object", type="cube", name="probe-cube", values={"SCA_X":6,"SCA_Y":6,"SCA_Z":6})["save_id"]
    image, cube_pixels = preview(camera, root/"cube.png")
    assert cube_pixels != empty_pixels, "cube did not change rendered pixels"
    saved = call("project_action", action="save")
    assert saved["saved"] and Path(saved["path"]).is_file(), saved
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    deadline = time.monotonic()+30
    while True:
        state = call("get_app_state")
        if state["assets_ready"] and not state["window_state"]:
            break
        assert time.monotonic() < deadline, "reopened native project did not become ready"
        time.sleep(.1)
    timeline = call("get_timeline", save_id=cube)
    assert timeline["name"] == "probe-cube", timeline
    reopened, reopened_pixels = preview(camera, root/"reopened.png")
    assert image == reopened and cube_pixels == reopened_pixels, "native preview changed after reopen"
print("limited native arm64 64x64 scene pixels and save/reopen verified (full regression not covered)", flush=True)
