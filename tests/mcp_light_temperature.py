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

def render(camera, frame=0, images=None):
    state = call("get_app_state")
    hashes = {}
    for renderer in ("standard", "realistic", "quick"):
        result = call_raw("render_camera_frame", {"camera_save_id": camera, "renderer": renderer,
                          "frame": frame, "width": 320, "height": 180, "samples": 2})
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II", png[16:24]) == (320, 180)
        hashes[renderer] = hashlib.sha256(png).hexdigest()
        if images is not None:
            images[renderer] = png
    assert call("get_app_state") == state
    return hashes

def png_pixels(png):
    offset, compressed = 8, []
    while offset + 12 <= len(png):
        size, kind = struct.unpack_from(">I4s", png, offset)
        data = png[offset + 8:offset + 8 + size]
        if kind == b"IHDR":
            width, height, bits, color, comp, filt, interlace = struct.unpack(">IIBBBBB", data)
            assert (bits, comp, filt, interlace) == (8, 0, 0, 0)
            channels = {2: 3, 6: 4}[color]
        elif kind == b"IDAT":
            compressed.append(data)
        elif kind == b"IEND":
            break
        offset += size + 12
    raw = zlib.decompress(b"".join(compressed))
    stride = width * channels
    assert len(raw) == height * (stride + 1)
    prior = bytearray(stride)
    pixels = bytearray()
    for y in range(height):
        i = y * (stride + 1)
        mode, row = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        assert mode <= 4
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = prior[x]
            c = prior[x - channels] if x >= channels else 0
            if mode == 1:
                v = a
            elif mode == 2:
                v = b
            elif mode == 3:
                v = (a + b) // 2
            elif mode == 4:
                p = a + b - c
                v = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            else:
                v = 0
            row[x] = (row[x] + v) & 255
        if channels == 4:
            pixels.extend(row)
        else:
            for x in range(0, stride, 3):
                pixels.extend(row[x:x+3])
                pixels.append(255)
        prior = row
    return bytes(pixels)

def report_pixels(before, after, frame):
    for renderer in before:
        if before[renderer] != after[renderer]:
            a, b = png_pixels(before[renderer]), png_pixels(after[renderer])
            assert len(a) == len(b)
            print("LIGHT_REOPEN_PIXELS", frame, renderer,
                  sum(a[i:i+4] != b[i:i+4] for i in range(0, len(a), 4)),
                  max(abs(x-y) for x,y in zip(a,b)),
                  hashlib.sha256(before[renderer]).hexdigest(), hashlib.sha256(after[renderer]).hexdigest(), flush=True)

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
    # The project writer stores only five decimal places. Author exact integer
    # aim angles before image comparisons across the serialization boundary.
    for sid in (camera, spot, area):
        angles = call("get_timeline", save_id=sid)["values"]
        authored = {axis: round(angles.get(axis, 0)) for axis in ("ROT_X", "ROT_Z")}
        call("set_timeline_values", save_id=sid, values=authored)
        actual = call("get_timeline", save_id=sid)["values"]
        assert all(actual.get(axis, 0) == value for axis, value in authored.items())
        print("LIGHT_AUTHORED_AIM", sid, authored, flush=True)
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
    def shadow_targets(values):
        return [{"save_id":sid,"shadows":enabled} for sid,enabled in values]
    def shadow_state():
        return {sid:call("get_timeline",save_id=sid)["casts_shadows"] for sid in lights}
    show(point)
    call("set_light_shadows",targets=shadow_targets([(sid,True) for sid in lights]))
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    clean=call("get_app_state")
    original={sid:call("get_timeline",save_id=sid) for sid in lights}
    assert all(shadow_state().values())
    for invalid in (
        [], [{"save_id":point,"shadows":0}], [{"save_id":point,"shadows":False},{"save_id":cube,"shadows":False}],
        [{"save_id":point,"shadows":False},{"save_id":point,"shadows":True}],
        [{"save_id":"missing","shadows":False}], [{"save_id":point,"shadows":False,"extra":True}],
    ):
        call_raw("set_light_shadows", {"targets":invalid}, error=True)
        assert call("get_app_state")==clean and {sid:call("get_timeline",save_id=sid) for sid in lights}==original
    call("set_timeline_flags",save_id=spot,lock=True)
    call("project_action",action="save")
    locked=call("get_app_state")
    call_raw("set_light_shadows",{"targets":shadow_targets([(point,False),(spot,False)])},error=True)
    assert call("get_app_state")==locked and all(shadow_state().values())
    call("set_timeline_flags",save_id=spot,lock=False)
    call("project_action",action="save")
    clean=call("get_app_state")
    baseline=render(camera)
    target=shadow_targets([(point,False),(spot,False),(area,True)])
    changed=call("set_light_shadows",targets=target)
    assert changed["changed"]==2 and changed["targets"]==[
        {"save_id":point,"casts_shadows":False,"changed":True},
        {"save_id":spot,"casts_shadows":False,"changed":True},
        {"save_id":area,"casts_shadows":True,"changed":False}]
    assert shadow_state()=={point:False,spot:False,area:True}
    state=call("get_app_state")
    assert state["project_changed"] and state["selected_save_ids"]==clean["selected_save_ids"] and state["timeline_marker"]==clean["timeline_marker"]
    shadowless=render(camera)
    assert baseline["realistic"]!=shadowless["realistic"], (baseline,shadowless)
    call("project_action",action="save")
    clean=call("get_app_state")
    assert call("set_light_shadows",targets=target)["changed"]==0 and call("get_app_state")==clean
    call("history_action",action="undo")
    assert all(shadow_state().values()) and render(camera)==baseline
    call("history_action",action="redo")
    assert shadow_state()=={point:False,spot:False,area:True} and render(camera)==shadowless
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert shadow_state()=={point:False,spot:False,area:True} and render(camera)==shadowless
    call("set_light_shadows",targets=shadow_targets([(sid,True) for sid in lights]))
    assert all(shadow_state().values()) and render(camera)==baseline
    print("native grouped light shadow casting: explicit point/spot/area flags, atomic rejection, one history action, selection, realistic render and reopen passed",flush=True)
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
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[cube])
    initial_beam=call("get_timeline",save_id=area)["keyframes"]
    wide=render(camera)
    call("set_timeline_values",save_id=area,frame=0,values={"LIGHT_AREA_SIZE_X":24,"LIGHT_AREA_SIZE_Z":24,"LIGHT_RANGE":180})
    narrow=render(camera)
    serial_beam=call("get_timeline",save_id=area)["keyframes"]
    assert all(narrow[r]!=wide[r] for r in ("standard","realistic"))
    call("history_action",action="undo")
    assert render(camera)==wide
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    clean=call("get_app_state")
    initial_beam=call("get_timeline",save_id=area)["keyframes"]
    for bad in ({"width":-1},{"width":"24"},{"width":24,"diameter":24},{"spot_radius":70},
                {"range":180,"fade":2},{"frame":9,"width":24},{"width":24,"size":24}):
        call_raw("configure_light_beam",dict({"save_id":area,"frame":0},**bad),error=True)
        assert call("get_app_state")==clean and call("get_timeline",save_id=area)["keyframes"]==initial_beam
    beam_args={"save_id":area,"frame":0,"width":24,"height":24,"range":180}
    typed=call("configure_light_beam",**beam_args)
    assert typed["changed"] and typed["existing_keyframe"] and typed["beam"]["width"]==24 and typed["beam"]["range"]==180
    def beam_keys(keys,reopened=False):
        return [{k:v for k,v in key.items() if k!="selected" and (not reopened or k!="id")} for key in keys]
    actual_beam=call("get_timeline",save_id=area)["keyframes"]
    assert beam_keys(actual_beam)==beam_keys(serial_beam) and render(camera)==narrow
    assert call("get_app_state")["selected_save_ids"]==clean["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==clean["timeline_marker"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert not call("configure_light_beam",**beam_args)["changed"] and call("get_app_state")==clean
    call("history_action",action="undo")
    assert beam_keys(call("get_timeline",save_id=area)["keyframes"])==beam_keys(initial_beam) and render(camera)==wide
    call("history_action",action="redo")
    assert render(camera)==narrow
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert beam_keys(call("get_timeline",save_id=area)["keyframes"],True)==beam_keys(serial_beam,True) and render(camera)==narrow
    call("configure_light_beam",save_id=area,frame=0,width=88,height=88,range=200)
    assert render(camera)==wide
    call("set_area_light_shape",save_id=area,shape="disk")
    disk_before=call("get_timeline",save_id=area)["keyframes"]
    disk_values=call("configure_light_beam",save_id=area,frame=0)["beam"]
    assert disk_values["diameter"]==88 and "width" not in disk_values and "height" not in disk_values
    call_raw("configure_light_beam",{"save_id":area,"frame":0,"height":24},error=True)
    assert call("get_timeline",save_id=area)["keyframes"]==disk_before
    disk_wide=render(camera)
    call("set_timeline_values",save_id=area,frame=0,values={"LIGHT_AREA_SIZE_X":24})
    disk_narrow=render(camera)
    assert all(disk_narrow[r]!=disk_wide[r] for r in ("standard","realistic"))
    call("history_action",action="undo")
    call("configure_light_beam",save_id=area,frame=0,diameter=24)
    assert call("get_timeline",save_id=area)["values"]["LIGHT_AREA_SIZE_Z"]==88 and render(camera)==disk_narrow
    call("history_action",action="undo")
    assert render(camera)==disk_wide
    call("set_area_light_shape",save_id=area,shape="rectangle")
    assert render(camera)==wide
    print("native grouped light beam area dimensions and disk diameter match raw keys, exact renders, history and persistence",flush=True)
    gobo = root / "temperature-gobo.png"
    gobo.write_bytes(gobo_png())
    resource = call("import_asset", path=str(gobo), type="texture")
    assert resource["ready"]
    call("set_timeline_values", save_id=area, values={"TEXTURE_OBJ": resource["save_id"],
         "LIGHT_SPOT_GOBO_H_OFFSET": 0.2, "LIGHT_SPOT_GOBO_V_REPEAT": 2})
    native_gobo = render(camera)
    assert all(native_gobo[r] != wide[r] for r in ("standard", "realistic"))
    show(spot)
    call("set_playback",marker=0,playing=False)
    original_gobo_path=Path(call("project_action",action="save")["path"])
    static_doc=json.loads(original_gobo_path.read_text(encoding="utf-8"))
    static_spot=next(t for t in static_doc["timelines"] if t["id"]==spot)
    if static_spot.get("animated",True):
        static_spot["animated"]=False
        static_spot["current_values"]=static_spot["keyframes"]["0"]
    static_path=original_gobo_path.with_name("static-gobo-reference.miproject")
    assert not static_path.exists()
    static_path.write_text(json.dumps(static_doc),encoding="utf-8")
    call("project_action",action="open",path=str(static_path))
    spot_before=call("get_timeline",save_id=spot)
    assert not spot_before["animated"],spot_before
    clear=call("configure_light_gobo",save_id=spot)
    assert clear["texture_save_id"] is None and not clear["changed"]
    clear_images=render(camera)
    spot_initial=call("get_timeline",save_id=spot)["values"]
    call("set_timeline_values",save_id=spot,values={"LIGHT_SPOT_RADIUS":20,"LIGHT_SPOT_SHARPNESS":0.75,"LIGHT_RANGE":160})
    spot_serial=call("get_timeline",save_id=spot)["values"]
    spot_narrow=render(camera)
    assert all(spot_narrow[r]!=clear_images[r] for r in ("standard","realistic"))
    call("history_action",action="undo")
    assert call("get_timeline",save_id=spot)["values"]==spot_initial and render(camera)==clear_images
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    clean=call("get_app_state")
    for bad in ({"spot_radius":0},{"spot_radius":151},{"spot_sharpness":-1},{"width":24},{"frame":0},{"range":True}):
        call_raw("configure_light_beam",dict({"save_id":spot},**bad),error=True)
        assert call("get_app_state")==clean and call("get_timeline",save_id=spot)["values"]==spot_initial
    typed=call("configure_light_beam",save_id=spot,spot_radius=20,spot_sharpness=0.75,range=160)
    assert typed["changed"] and not typed["existing_keyframe"] and typed["beam"]["spot_radius"]==20
    assert call("get_timeline",save_id=spot)["values"]==spot_serial and render(camera)==spot_narrow
    assert call("get_app_state")["selected_save_ids"]==clean["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==clean["timeline_marker"]
    call("history_action",action="undo")
    assert render(camera)==clear_images
    call("history_action",action="redo")
    assert render(camera)==spot_narrow
    call("history_action",action="undo")
    assert render(camera)==clear_images
    print("native static spotlight beam radius and edge match raw values, exact render and undo history",flush=True)
    call("set_timeline_values",save_id=spot,values={"TEXTURE_OBJ":resource["save_id"],
         "LIGHT_SPOT_GOBO_H_OFFSET":0.125,"LIGHT_SPOT_GOBO_V_OFFSET":-0.25,
         "LIGHT_SPOT_GOBO_H_REPEAT":2,"LIGHT_SPOT_GOBO_V_REPEAT":1.5})
    serial_spot=call("get_timeline",save_id=spot)
    spot_images=render(camera)
    assert all(clear_images[r]!=spot_images[r] for r in ("standard","realistic"))
    call("history_action",action="undo")
    assert render(camera)==clear_images
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    clean=call("get_app_state")
    initial_spot=call("get_timeline",save_id=spot)
    for bad in ({"save_id":point},{"texture_save_id":"missing"},{"texture_save_id":cube},{"repeat":[1,-1]},
                {"offset":[1]},{"offset":[1,"2"]},{"frame":0},{"extra":1}):
        call_raw("configure_light_gobo",dict({"save_id":spot,"texture_save_id":resource["save_id"]},**bad),error=True)
        assert call("get_app_state")==clean and call("get_timeline",save_id=spot)==initial_spot
    gobo_args={"save_id":spot,"texture_save_id":resource["save_id"],"offset":[0.125,-0.25],"repeat":[2,1.5]}
    typed=call("configure_light_gobo",**gobo_args)
    assert typed["changed"] and typed["texture_ready"] and typed["texture_save_id"]==resource["save_id"]
    assert typed["offset"]==[0.125,-0.25] and typed["repeat"]==[2,1.5]
    assert call("get_timeline",save_id=spot)["values"]==serial_spot["values"] and render(camera)==spot_images
    assert call("get_app_state")["selected_save_ids"]==clean["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==clean["timeline_marker"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert not call("configure_light_gobo",**gobo_args)["changed"] and call("get_app_state")==clean
    call("history_action",action="undo")
    assert render(camera)==clear_images and call("configure_light_gobo",save_id=spot)["texture_save_id"] is None
    call("history_action",action="redo")
    assert render(camera)==spot_images
    cleared=call("configure_light_gobo",save_id=spot,texture_save_id=None)
    assert cleared["changed"] and cleared["texture_save_id"] is None and cleared["offset"]==typed["offset"] and cleared["repeat"]==typed["repeat"]
    assert render(camera)==clear_images
    call("history_action",action="undo")
    assert render(camera)==spot_images
    call("history_action",action="redo")
    assert render(camera)==clear_images
    call("project_action",action="open",path=str(original_gobo_path))
    show(area)
    assert render(camera)==native_gobo
    print("native static spotlight gobo typed texture offset repeat and clear match raw native renders and history",flush=True)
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
    images0, images10 = {}, {}
    frame0, frame10 = render(camera, 0, images0), render(camera, 10, images10)
    assert all(frame0[r] != frame10[r] for r in ("standard", "realistic"))
    saved = call("project_action", action="save")
    assert saved["saved"]
    clean = call("get_app_state")
    assert not set_temperature(area, 10000, frame=10)["changed"]
    assert call("get_app_state") == clean
    def scene_values():
        result = {}
        for sid in (camera, cube, *lights):
            row = call("get_timeline", save_id=sid)
            result[row["name"]] = {"values": row["values"], "keyframes": {str(k["frame"]): k["values"] for k in row["keyframes"]}}
        return result
    preopen = scene_values()
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    postopen = scene_values()
    for name in preopen:
        if preopen[name] != postopen[name]:
            print("LIGHT_REOPEN_FIELDS", name, preopen[name], postopen[name], flush=True)
    assert {row["frame"]: row["values"].get("LIGHT_COLOR", 0xffffff)
            for row in call("get_timeline", save_id=area)["keyframes"] if row["frame"] in expected} == expected
    post0, post10 = {}, {}
    after0, after10 = render(camera, 0, post0), render(camera, 10, post10)
    if after0 != frame0 or after10 != frame10:
        report_pixels(images0, post0, 0)
        report_pixels(images10, post10, 10)
    assert after0 == frame0 and after10 == frame10, (frame0, after0, frame10, after10)

    for sid in lights:
        call("set_timeline_flags",save_id=sid,hide=False)
    call("set_timeline_values",save_id=point,frame=0,values={"LIGHT_STRENGTH":3})
    call("set_timeline_values",save_id=spot,frame=0,values={"LIGHT_STRENGTH":3})
    call("select_timelines",save_ids=[cube])
    call("set_playback",marker=0,playing=False)
    call("project_action",action="save")
    def output_keys(reopened=False):
        return {sid:[{k:v for k,v in key.items() if k!="selected" and (not reopened or k!="id")}
                     for key in call("get_timeline",save_id=sid)["keyframes"]] for sid in lights}
    def output_images():
        return {frame:render(camera,frame) for frame in (0,10)}
    initial=output_keys()
    initial_images=output_images()
    group=[
        {"save_id":point,"frame":0,"strength":1.5,"color":"#ff4020"},
        {"save_id":spot,"frame":0,"specular_strength":0.5,"strength":2.25},
        {"save_id":area,"frame":10,"kelvin":3200,"volume_strength":0.5},
    ]
    call("set_timeline_values",save_id=point,frame=0,values={"LIGHT_STRENGTH":1.5,"LIGHT_COLOR":"#ff4020"})
    call("set_timeline_values",save_id=spot,frame=0,values={"LIGHT_SPECULAR_STRENGTH":0.5,"LIGHT_STRENGTH":2.25})
    call("set_timeline_values",save_id=area,frame=10,values={"LIGHT_VOLUME_STRENGTH":0.5})
    warm=set_temperature(area,3200,frame=10)
    assert warm["changed"]
    serial=output_keys()
    serial_images=output_images()
    assert all(initial_images[frame][mode]!=serial_images[frame][mode] for frame in (0,10) for mode in ("standard","realistic"))
    for _ in range(4):
        call("history_action",action="undo")
    assert output_keys()==initial and output_images()==initial_images
    call("select_timelines",save_ids=[cube])
    call("set_playback",marker=0,playing=False)
    call("project_action",action="save")
    state=call("get_app_state")
    for bad in ([],group[:1]+[group[0]],group[:1]+[dict(group[1],frame=99)],
                group[:1]+[dict(group[1],strength=-1)],group[:1]+[dict(group[1],color="#xx0000")],
                group[:1]+[dict(group[2],color="#ffffff")],group[:1]+[dict(group[2],kelvin=20001)],
                group[:1]+[dict(group[1],save_id=cube)],group[:1]+[dict(group[1],extra=True)]):
        call_raw("set_light_output_keys",{"targets":bad},error=True)
        assert call("get_app_state")==state and output_keys()==initial
    result=call("set_light_output_keys",targets=group)
    assert result["changed"]==3 and result["undo_grouped"] and result["targets"][2]["color"]==warm["color"]
    assert output_keys()==serial and output_images()==serial_images
    assert call("get_app_state")["timeline_marker"]==state["timeline_marker"]
    assert call("get_app_state")["selected_save_ids"]==state["selected_save_ids"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert call("set_light_output_keys",targets=group)["changed"]==0 and call("get_app_state")==clean
    call("select_timelines",save_ids=[spot])
    call("history_action",action="undo")
    assert output_keys()==initial and output_images()==initial_images
    call("history_action",action="redo")
    assert output_keys()==serial and output_images()==serial_images
    authored={sid:[{k:v for k,v in key.items() if k!="id"} for key in keys] for sid,keys in serial.items()}
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert output_keys(reopened=True)==authored and output_images()==serial_images
    print("native grouped light output keys match serial strength and Kelvin edits, exact renders, one-action history and persistence",flush=True)

    def falloff_state():
        return {sid:call("get_timeline",save_id=sid)["falloff_mode"] for sid in lights}
    legacy=dict.fromkeys(lights,"legacy")
    inverse=dict.fromkeys(lights,"inverse_square")
    assert falloff_state()==legacy
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[cube])
    saved=call("project_action",action="save")
    original_path=Path(saved["path"])
    original_images=output_images()
    document=json.loads(original_path.read_text(encoding="utf-8"))
    found=0
    for timeline in document["timelines"]:
        if timeline["id"] in lights:
            timeline["realistic_falloff"]=True
            found+=1
    assert found==3
    reference=original_path.with_name("falloff-reference.miproject")
    assert not reference.exists()
    reference.write_text(json.dumps(document),encoding="utf-8")
    call("project_action",action="open",path=str(reference))
    assert falloff_state()==inverse
    reference_images=output_images()
    assert all(reference_images[frame][mode]!=original_images[frame][mode] for frame in (0,10) for mode in ("standard","realistic"))
    call("project_action",action="open",path=str(original_path))
    assert falloff_state()==legacy and output_images()==original_images
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    clean=call("get_app_state")
    initial=output_keys()
    targets=[{"save_id":sid,"mode":"inverse_square"} for sid in lights]
    for bad in ([],targets[:1]+[targets[0]],targets[:1]+[{"save_id":cube,"mode":"inverse_square"}],
                targets[:1]+[{"save_id":spot,"mode":"unknown"}],targets[:1]+[{"save_id":spot,"mode":True}],
                targets[:1]+[{"save_id":"missing","mode":"inverse_square"}]):
        call_raw("set_light_falloff",{"targets":bad},error=True)
        assert falloff_state()==legacy and call("get_app_state")==clean and output_keys()==initial
    call("set_timeline_flags",save_id=spot,lock=True)
    call("project_action",action="save")
    locked=call("get_app_state")
    call_raw("set_light_falloff",{"targets":targets},error=True)
    assert falloff_state()==legacy and call("get_app_state")==locked
    call("set_timeline_flags",save_id=spot,lock=False)
    call("project_action",action="save")
    clean=call("get_app_state")
    result=call("set_light_falloff",targets=targets)
    assert result["changed"]==3 and result["targets"]==[dict(t,changed=True) for t in targets]
    assert falloff_state()==inverse and output_keys()==initial and output_images()==reference_images
    assert call("get_app_state")["selected_save_ids"]==clean["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==clean["timeline_marker"]
    call("project_action",action="save")
    clean=call("get_app_state")
    assert call("set_light_falloff",targets=targets)["changed"]==0 and call("get_app_state")==clean
    call("select_timelines",save_ids=[spot])
    call("history_action",action="undo")
    assert falloff_state()==legacy and output_keys()==initial and output_images()==original_images
    call("history_action",action="redo")
    assert falloff_state()==inverse and output_keys()==initial and output_images()==reference_images
    saved=call("project_action",action="save")
    converted=json.loads(Path(saved["path"]).read_text(encoding="utf-8"))
    assert {t["id"]:bool(t["realistic_falloff"]) for t in converted["timelines"] if t["id"] in lights}==dict.fromkeys(lights,True)
    call("project_action",action="open",path=saved["path"])
    assert falloff_state()==inverse and output_images()==reference_images
    print("native inverse-square light falloff matches saved-file shader oracle, grouped history and reopen passed",flush=True)

    show(area)
    call("set_playback",marker=10,playing=False)
    call("select_timelines",save_ids=[cube])
    call("project_action",action="save")
    state=call("get_app_state")
    orig=call("get_timeline",save_id=area)["keyframes"]
    before_images=render(camera,10)
    read=call("configure_light_gobo",save_id=area,frame=10)
    assert read["texture_save_id"]==resource["save_id"] and read["existing_keyframe"]
    call_raw("configure_light_gobo",{"save_id":area,"offset":[0.25,0.25]},error=True)
    call_raw("configure_light_gobo",{"save_id":area,"frame":9,"offset":[0.25,0.25]},error=True)
    assert call("get_app_state")==state and call("get_timeline",save_id=area)["keyframes"]==orig
    typed=call("configure_light_gobo",save_id=area,frame=10,texture_save_id=None,offset=[0.25,0.25],repeat=[3,2])
    assert typed["changed"] and typed["texture_save_id"] is None and typed["offset"]==[0.25,0.25] and typed["repeat"]==[3,2]
    cleared_keys=call("get_timeline",save_id=area)["keyframes"]
    cleared_images=render(camera,10)
    assert all(before_images[r]!=cleared_images[r] for r in ("standard","realistic"))
    assert call("get_app_state")["selected_save_ids"]==state["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"]==state["timeline_marker"]
    call("history_action",action="undo")
    assert call("get_timeline",save_id=area)["keyframes"]==orig and render(camera,10)==before_images
    call("history_action",action="redo")
    assert call("get_timeline",save_id=area)["keyframes"]==cleared_keys and render(camera,10)==cleared_images
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    def authored_gobo_keys(keys):
        return [{k:v for k,v in key.items() if k not in ("id","selected")} for key in keys]
    assert authored_gobo_keys(call("get_timeline",save_id=area)["keyframes"])==authored_gobo_keys(cleared_keys)
    assert render(camera,10)==cleared_images
    assert call("configure_light_gobo",save_id=area,frame=0)["texture_save_id"]==resource["save_id"]
    assert call("configure_light_gobo",save_id=area,frame=10)["texture_save_id"] is None
    print("native keyed area gobo resource clearing preserves other keys, exact render history and reopen passed",flush=True)

with tempfile.TemporaryDirectory(prefix="minions-fog-light-slots-") as tmp:
    call("project_action", action="new", name="volumetric light capacity", folder=str(Path(tmp)/"project"))
    camera = call("create_object", type="camera", name="top camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[0,0,200], target=[0,0,0])
    call("set_timeline_values", save_id=camera, values={"ROT_X":90,"ROT_Z":0,"CAM_FOV":60})
    call("set_environment", sunlight_strength=0, sunlight_color="#000000", ambient_color="#101010",
         ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45, twilight=False, brightness=1)
    volume = call("create_object", type="cube", name="fog volume", values={"POS_Z":20,"SCA_X":6,"SCA_Y":6,
                  "SCA_Z":3,"FOG_VOLUME_ENABLED":True,"FOG_VOLUME_DENSITY":.08,
                  "FOG_VOLUME_SCATTERING":1,"FOG_VOLUME_COLOR":"#FFFFFF"})["save_id"]
    black = []
    for i in range(31):
        black.append(call("create_object", type="point_light", name=f"black light {i}",
                     values={"POS_X":i-15,"POS_Z":80,"LIGHT_RANGE":200,"LIGHT_STRENGTH":1,
                             "LIGHT_VOLUME_STRENGTH":1,"LIGHT_COLOR":"#000000"})["save_id"])
    area = call("create_object", type="area_light", name="late fog emitter",
                values={"POS_X":0,"POS_Y":0,"POS_Z":80,"ROT_X":90,"ROT_Z":0,"LIGHT_RANGE":200,
                        "LIGHT_STRENGTH":3,"LIGHT_VOLUME_STRENGTH":3,"LIGHT_COLOR":"#FFFFFF",
                        "LIGHT_AREA_SIZE_X":80,"LIGHT_AREA_SIZE_Z":80})["save_id"]
    call("set_light_shadows", targets=shadow_targets([(sid,False) for sid in black+[area]]))
    call("set_playback", marker=0, playing=False)
    for sid in black:
        call("set_timeline_flags", save_id=sid, hide=True)
    call("set_timeline_flags", save_id=area, hide=True)
    off = render(camera)
    call("set_timeline_flags", save_id=area, hide=False)
    lit = render(camera)
    assert all(lit[r] != off[r] for r in ("standard","realistic")), (off,lit)
    for sid in black:
        call("set_timeline_flags", save_id=sid, hide=False)
    crowded = render(camera)
    print("FOG_LIGHT_CAPACITY", off, lit, crowded, flush=True)
    assert all(crowded[r] == off[r] and crowded[r] != lit[r] for r in ("standard","realistic")), (off,lit,crowded)
    print("native baseline confirms 31 black lights suppress late contributing volumetric light",flush=True)
    call("set_timeline_flags", save_id=area, hide=True)
    crowded_off = render(camera)
    assert all(crowded_off[r] == off[r] for r in ("standard","realistic"))
    print("native baseline off controls match exact legacy fog render",flush=True)

print("native area light and kelvin setting: independent color math, point/spot/area direct RGB parity, native area size/gobo, invalid/no-op, keyframes/history and save/reopen")
