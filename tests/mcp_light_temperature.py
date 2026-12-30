import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call_raw(name, args=None, error=False):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args or {}}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, result)
    return result

def call(name, /, **args):
    return json.loads(call_raw(name, args)["content"][0]["text"])

def render(camera, frame=0):
    state = call("get_app_state")
    hashes = {}
    for renderer in ("standard", "realistic", "quick"):
        result = call_raw("render_camera_frame", {"camera_save_id": camera, "renderer": renderer,
                          "frame": frame, "width": 320, "height": 180, "samples": 2})
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II", png[16:24]) == (320, 180)
        hashes[renderer] = hashlib.sha256(png).hexdigest()
    assert call("get_app_state") == state
    return hashes

def linear(kelvin):
    curves = (
        ((0.362, 442, .0624, .0374), (1.056, 599.8, .0264, .0323), (-.065, 501.1, .049, .0382)),
        ((.821, 568.8, .0213, .0247), (.286, 530.9, .0613, .0322)),
        ((1.217, 437, .0845, .0278), (.681, 459, .0385, .0725)),
    )
    def spectrum(wavelength):
        return (560 / wavelength) ** 5 / math.expm1(1.438776877e7 / (wavelength * kelvin))
    xyz = [
        math.fsum(spectrum(w) * math.fsum(a * math.exp(-.5 * ((w-c) * (l if w<c else r))**2)
                                         for a,c,l,r in curve) for w in range(380, 781))
        for curve in curves]
    matrix = ((3.2404542, -1.5371385, -.4985314), (-.969266, 1.8760108, .041556),
              (.0556434, -.2040259, 1.0572252))
    return [math.fsum(a*b for a,b in zip(row, xyz)) for row in matrix]

white = linear(6500)
def reference(kelvin):
    rgb = [max(0, a/b) for a,b in zip(linear(kelvin), white)]
    peak = max(rgb)
    return tuple(round(255 * x / peak) for x in rgb)

def rgb(hex_color):
    assert len(hex_color) == 7 and hex_color[0] == "#"
    return tuple(int(hex_color[i:i+2], 16) for i in (1, 3, 5))

def bgr(hex_color):
    r, g, b = rgb(hex_color)
    return r | (g << 8) | (b << 16)

def light_color(sid):
    return call("get_timeline", save_id=sid)["values"].get("LIGHT_COLOR", 0xffffff)

def set_temperature(sid, kelvin, **kw):
    result = call("set_light_temperature", save_id=sid, kelvin=kelvin, **kw)
    assert result["save_id"] == sid and result["kelvin"] == kelvin
    color = result["color"]
    expected = reference(kelvin)
    assert max(rgb(color)) == 255 and all(abs(a-b) <= 2 for a,b in zip(rgb(color), expected)), (
        kelvin, color, expected)
    if kelvin == 6500:
        assert color == "#FFFFFF"
    print("LIGHT_KELVIN", kelvin, color, expected, flush=True)
    return result

def chunk(name, data):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data) & 0xffffffff)

def gobo_png():
    pixels = b"".join(b"\0" + b"".join(bytes((255 if x < 8 else 64, 255 if y < 8 else 128, 255, 255))
                                     for x in range(16)) for y in range(16))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b"")

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-light-temperature-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="temperature lighting", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="light camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[110, -200, 100], target=[0, 0, 14])
    call("set_environment", sunlight_strength=0, sunlight_color="#000000", ambient_color="#101010",
         ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45, twilight=False)
    cube = call("create_object", type="cube", name="light swatch", values={"POS_Z": 8, "RGB_MUL": "#C0C0C0"})["save_id"]
    call("create_object", type="cube", name="light floor", values={"POS_Z": -6, "SCA_X": 8, "SCA_Y": 8, "SCA_Z": .5, "RGB_MUL": "#C0C0C0"})
    common = {"POS_X": 0, "POS_Y": -64, "POS_Z": 64, "LIGHT_RANGE": 200, "LIGHT_STRENGTH": 3,
              "LIGHT_COLOR": "#FFFFFF"}
    point = call("create_object", type="point_light", name="point", values=common)["save_id"]
    spot = call("create_object", type="spot_light", name="spot", values=dict(common, LIGHT_SPOT_RADIUS=70),
                look_at=[0, 0, 8])["save_id"]
    area = call("create_object", type="area_light", name="area", values=dict(common, LIGHT_AREA_SIZE_X=88,
                LIGHT_AREA_SIZE_Z=88), look_at=[0, 0, 8])["save_id"]
    lights = (point, spot, area)
    assert len({call("get_timeline", save_id=sid)["type_id"] for sid in lights}) == 3
    info = call("get_timeline", save_id=area)
    assert "area" in info["type"].lower()
    assert info["values"]["LIGHT_AREA_SIZE_X"] == info["values"]["LIGHT_AREA_SIZE_Z"] == 88
    call("set_playback", marker=0, playing=False)
    assert call("project_action", action="save")["saved"]
    clean = call("get_app_state")
    states = [call("get_timeline", save_id=sid) for sid in lights]
    for invalid in ({"save_id": cube, "kelvin": 3200}, {"save_id": point, "kelvin": 999},
                    {"save_id": area, "kelvin": 20001}, {"save_id": spot, "kelvin": "3200"},
                    {"save_id": spot, "kelvin": True}, {"save_id": point},
                    {"save_id": "missing", "kelvin": 3200}, {"save_id": point, "kelvin": 3200, "frame": 0.5},
                    {"save_id": point, "kelvin": 3200, "frame": -1},
                    {"save_id": area, "kelvin": 3200, "strength": 5}):
        call_raw("set_light_temperature", invalid, error=True)
        assert call("get_app_state") == clean and [call("get_timeline", save_id=sid) for sid in lights] == states

    def show(sid):
        for item in lights:
            call("set_timeline_flags", save_id=item, hide=item != sid)
    for sid in lights:
        show(sid)
        call("set_timeline_values", save_id=sid, values={"LIGHT_COLOR": "#FFFFFF"})
        base = render(camera)
        assert call("project_action", action="save")["saved"]
        clean = call("get_app_state")
        same = set_temperature(sid, 6500)
        assert not same["changed"] and call("get_app_state") == clean
        warm = set_temperature(sid, 3200)
        assert warm["changed"] and light_color(sid) == bgr(warm["color"])
        assert rgb(warm["color"])[0] > rgb(warm["color"])[2]
        actual = render(camera)
        assert all(actual[r] != base[r] for r in ("standard", "realistic")), (sid, base, actual)
        assert call("history_action", action="undo")["ok"] and light_color(sid) == 0xffffff
        assert render(camera) == base
        call("set_timeline_values", save_id=sid, values={"LIGHT_COLOR": warm["color"]})
        assert render(camera) == actual
        assert call("history_action", action="undo")["ok"] and light_color(sid) == 0xffffff
        cool = set_temperature(sid, 8000)
        assert light_color(sid) == bgr(cool["color"]) and rgb(cool["color"])[2] > rgb(cool["color"])[0]
        cool_image = render(camera)
        assert all(cool_image[r] != actual[r] for r in ("standard", "realistic"))
        call("set_timeline_values", save_id=sid, values={"LIGHT_COLOR": "#40C080"})
        assert light_color(sid) == bgr("#40C080")
        call("set_timeline_values", save_id=sid, values={"LIGHT_COLOR": "#FFFFFF"})

    show(area)
    wide = render(camera)
    call("set_timeline_values", save_id=area, values={"LIGHT_AREA_SIZE_X": 24, "LIGHT_AREA_SIZE_Z": 24})
    narrow = render(camera)
    assert all(narrow[r] != wide[r] for r in ("standard", "realistic"))
    call("set_timeline_values", save_id=area, values={"LIGHT_AREA_SIZE_X": 88, "LIGHT_AREA_SIZE_Z": 88})
    assert render(camera) == wide
    gobo = root / "temperature-gobo.png"
    gobo.write_bytes(gobo_png())
    resource = call("import_asset", path=str(gobo), type="texture")
    assert resource["ready"]
    call("set_timeline_values", save_id=area, values={"TEXTURE_OBJ": resource["save_id"],
         "LIGHT_SPOT_GOBO_H_OFFSET": 0.2, "LIGHT_SPOT_GOBO_V_REPEAT": 2})
    native_gobo = render(camera)
    assert all(native_gobo[r] != wide[r] for r in ("standard", "realistic"))
    before = call("get_timeline", save_id=area)["values"]
    for kelvin in (1000, 2700, 5600, 10000, 20000):
        result = set_temperature(area, kelvin)
        assert light_color(area) == bgr(result["color"])
    after = call("get_timeline", save_id=area)["values"]
    assert {k:v for k,v in before.items() if k != "LIGHT_COLOR"} == {k:v for k,v in after.items() if k != "LIGHT_COLOR"}

    first = set_temperature(area, 2700, frame=0)
    last = set_temperature(area, 10000, frame=10)
    expected = {0: bgr(first["color"]), 10: bgr(last["color"])}
    assert {row["frame"]: row["values"].get("LIGHT_COLOR", 0xffffff)
            for row in call("get_timeline", save_id=area)["keyframes"] if row["frame"] in expected} == expected
    frame0, frame10 = render(camera, 0), render(camera, 10)
    assert all(frame0[r] != frame10[r] for r in ("standard", "realistic"))
    saved = call("project_action", action="save")
    assert saved["saved"]
    clean = call("get_app_state")
    assert not set_temperature(area, 10000, frame=10)["changed"]
    assert call("get_app_state") == clean
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    assert render(camera, 0) == frame0 and render(camera, 10) == frame10
    assert {row["frame"]: row["values"].get("LIGHT_COLOR", 0xffffff)
            for row in call("get_timeline", save_id=area)["keyframes"] if row["frame"] in expected} == expected

print("native area light and kelvin setting: independent color math, point/spot/area direct RGB parity, native area size/gobo, invalid/no-op, keyframes/history and save/reopen")
