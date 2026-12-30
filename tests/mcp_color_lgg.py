import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import zlib
from png_corner import png_corner
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call_raw(name, args=None, error=False):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args or {}}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError")) == error, result
    return result

def call(name, /, **args):
    return json.loads(call_raw(name, args)["content"][0]["text"])

def grade():
    return call("get_color_grading")

def rgba_pixels(png, alpha_only=False):
    offset, parts = 8, []
    while offset + 12 <= len(png):
        size, kind = struct.unpack_from(">I4s", png, offset)
        chunk = png[offset + 8:offset + 8 + size]
        if kind == b"IHDR":
            width, height, bits, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", chunk)
            assert (bits, compression, filtering, interlace) == (8, 0, 0, 0)
            channels = {2: 3, 6: 4}[color]
        elif kind == b"IDAT":
            parts.append(chunk)
        elif kind == b"IEND":
            break
        offset += 12 + size
    if alpha_only and channels == 3:
        return bytes([255]) * (width * height)
    raw = zlib.decompress(b"".join(parts))
    stride = width * channels
    assert len(raw) == height * (stride + 1)
    previous = bytearray(stride)
    rgba = bytearray()
    for y in range(height):
        kind = raw[y * (stride + 1)]
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        assert 0 <= kind <= 4
        for x in range(stride):
            left = row[x - channels] if x >= channels else 0
            up = previous[x]
            upper_left = previous[x - channels] if x >= channels else 0
            if kind == 1:
                predictor = left
            elif kind == 2:
                predictor = up
            elif kind == 3:
                predictor = (left + up) // 2
            elif kind == 4:
                p = left + up - upper_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upper_left)
                predictor = left if pa <= pb and pa <= pc else (up if pb <= pc else upper_left)
            else:
                predictor = 0
            row[x] = (row[x] + predictor) & 255
        if alpha_only:
            rgba.extend(row[3::4])
        elif channels == 4:
            rgba.extend(row)
        else:
            for x in range(0,stride,3):
                rgba.extend(row[x:x+3])
                rgba.append(255)
        previous = row
    return rgba

def alpha_digest(png):
    return hashlib.sha256(rgba_pixels(png,alpha_only=True)).hexdigest()

def histogram_oracle(png):
    bins={k:[0]*256 for k in ("red","green","blue","luma_rec709_code")}
    counts=dict.fromkeys(("transparent_pixels","partial_alpha_pixels","opaque_pixels","visible_pixels",
                         "rgb_black_pixels","rgb_white_pixels","any_channel_zero_pixels","any_channel_255_pixels"),0)
    pixels=rgba_pixels(png)
    for i in range(0,len(pixels),4):
        r,g,b,a=pixels[i:i+4]
        if a==0:
            counts["transparent_pixels"]+=1
            continue
        counts["visible_pixels"]+=1
        counts["opaque_pixels" if a==255 else "partial_alpha_pixels"]+=1
        counts["rgb_black_pixels"]+=max(r,g,b)==0
        counts["rgb_white_pixels"]+=min(r,g,b)==255
        counts["any_channel_zero_pixels"]+=min(r,g,b)==0
        counts["any_channel_255_pixels"]+=max(r,g,b)==255
        for k,value in zip(bins,(r,g,b,(2126*r+7152*g+722*b+5000)//10000)):
            bins[k][value]+=1
    return dict(counts,**bins)

def render(camera, transparent=False):
    state = call("get_app_state")
    output = {}
    for renderer in ("standard", "realistic", "quick"):
        result = call_raw("render_camera_frame", {
            "camera_save_id": camera, "renderer": renderer, "width": 320, "height": 180,
            "samples": 2, "frame": 0, "remove_background": transparent,
        })
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
        assert struct.unpack(">II", png[16:24]) == (320, 180)
        output[renderer] = (hashlib.sha256(png).hexdigest(), png_corner(png), alpha_digest(png))
    assert call("get_app_state") == state
    return output

def lgg():
    values = grade()
    return (values["lift"], values["grade_gamma"], values["gain"])

def set_lgg(lift=0, gamma=1, gain=1):
    result = call("set_color_grading", lift=lift, grade_gamma=gamma, gain=gain)
    assert (result["lift"], result["grade_gamma"], result["gain"]) == (lift, gamma, gain)
    return result

def expected(rgb, lift, gamma, gain):
    values = [channel / 255.0 for channel in rgb[:3]]
    lifted = [max(0.0, c + lift * (1.0 - c)) for c in values]
    return tuple(round(255 * min(1.0, max(0.0, c ** (1.0 / gamma) * gain))) for c in lifted)

def check_swatch(base, actual, lift, gamma, gain):
    for renderer in ("standard", "realistic"):
        source, result = base[renderer][1], actual[renderer][1]
        target = expected(source, lift, gamma, gain)
        assert source[3] == result[3] == 255
        assert base[renderer][2] == actual[renderer][2]
        assert all(abs(a - b) <= 1 for a, b in zip(result[:3], target)), (
            renderer, source, result, target, (lift, gamma, gain))
        print("LGG_SWATCH", renderer, (lift, gamma, gain), source, target, result, flush=True)
    assert base["quick"] == actual["quick"]

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-project-lgg-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="lgg", folder=str(root / "project"))
    camera = call("create_object", type="camera", name="grading camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="grading gray", values={"POS_Z": 8, "RGB_MUL": "#808080"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45,
         sky_color="#7090A0", twilight=False, brightness=1)
    call("set_color_grading", tonemapper="aces", exposure=1, gamma=2.2, warmth=0)
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"] and lgg() == (0, 1, 1)
    path = saved["path"]
    clean = call("get_app_state")
    base = render(camera)
    transparent = render(camera, True)
    assert not clean["project_changed"]
    histograms={}
    for mode in ("standard","realistic","quick"):
        for alpha in (False,True):
            args={"camera_save_id":camera,"renderer":mode,"width":96,"height":64,"frame":0,"samples":2,"remove_background":alpha}
            actual=call_raw("render_camera_frame",dict(args,tone_histogram=True))
            plain=call_raw("render_camera_frame",args)
            meta=json.loads(actual["content"][0]["text"])
            assert actual["content"][1]==plain["content"][1] and "tone_histogram" not in json.loads(plain["content"][0]["text"])
            png=base64.b64decode(actual["content"][1]["data"],validate=True)
            expected_histogram=histogram_oracle(png)
            assert meta["tone_histogram"]==expected_histogram
            assert expected_histogram["visible_pixels"]+expected_histogram["transparent_pixels"]==96*64
            assert all(sum(expected_histogram[k])==expected_histogram["visible_pixels"] for k in ("red","green","blue","luma_rec709_code"))
            if alpha:
                assert expected_histogram["transparent_pixels"]>0 and expected_histogram["visible_pixels"]>0
            else:
                assert expected_histogram["opaque_pixels"]==96*64
            histograms[mode,alpha]=expected_histogram
    for invalid in (None,0,"true"):
        call_raw("render_camera_frame",{"camera_save_id":camera,"tone_histogram":invalid},error=True)
    assert call("get_app_state")==clean
    print("native render tone histograms match exact PNG pixels, RGB luma and alpha coverage in all renderers",flush=True)
    lut_path=root/"swap.cube"
    lut_text='TITLE "Swap #1" # exported title\nLUT_3D_SIZE 2\n'
    lut_text+="".join(f"{b} {g} {r}\n" for b in (0,1) for g in (0,1) for r in (0,1))
    lut_path.write_text(lut_text,encoding="utf-8-sig")
    for mode in ("standard","realistic"):
        for alpha in (False,True):
            args={"camera_save_id":camera,"renderer":mode,"width":96,"height":64,"frame":0,"samples":2,"remove_background":alpha}
            def lut_preview(**extra):
                result=call_raw("render_camera_frame",dict(args,**extra))
                return (json.loads(result["content"][0]["text"]),
                        rgba_pixels(base64.b64decode(result["content"][1]["data"],validate=True)))
            _,original_rgb=lut_preview()
            metadata,swapped=lut_preview(lut_path=str(lut_path),lut_intensity=1)
            expected_swap=bytearray(original_rgb)
            for i in range(0,len(expected_swap),4):
                if expected_swap[i+3]:
                    expected_swap[i],expected_swap[i+2]=expected_swap[i+2],expected_swap[i]
            assert metadata["lut_applied"] and metadata["lut_size"]==2 and metadata["lut_type"]=="3d"
            assert swapped==expected_swap and (alpha or swapped!=original_rgb)
            _,neutral=lut_preview(lut_path=str(lut_path),lut_intensity=0)
            assert neutral==original_rgb
    assert call("get_app_state")==clean
    print("native 3d cube LUT BOM and quoted title preserve exact swapped RGB pixels, alpha and neutral preview",flush=True)
    before = grade()
    assert set_lgg() == before
    assert call("get_app_state") == clean

    for invalid in ({"lift": -1.01}, {"lift": 1.01}, {"grade_gamma": 0},
                    {"grade_gamma": 4.01}, {"gain": -0.01}, {"gain": 4.01},
                    {"gain": "1"}, {"lift": True}, {"warmth": 0.8, "lift": 2}):
        call_raw("set_color_grading", invalid, error=True)
        assert grade() == before and call("get_app_state") == clean
    assert render(camera) == base

    set_lgg(lift=0.2)
    lifted = render(camera)
    check_swatch(base, lifted, 0.2, 1, 1)
    assert all(lifted[r][0] != base[r][0] for r in ("standard", "realistic"))
    assert call("get_app_state")["project_changed"]
    assert call("history_action", action="undo")["ok"] and lgg() == (0, 1, 1)
    assert render(camera) == base
    assert call("history_action", action="redo")["ok"] and lgg() == (0.2, 1, 1)
    assert render(camera) == lifted

    for params in ((0, 2, 1), (0, 1, 0.75), (-0.15, 1.4, 1.2), (-1, 0.1, 4), (0, 1, 0)):
        set_lgg(*params)
        output = render(camera)
        check_swatch(base, output, *params)
        assert all(output[r][0] != base[r][0] for r in ("standard", "realistic"))

    combo = (-0.15, 1.4, 1.2)
    set_lgg(*combo)
    graded = render(camera)
    graded_transparent = render(camera, True)
    for renderer in ("standard", "realistic"):
        assert graded_transparent[renderer][1][3] == transparent[renderer][1][3] == 0
        assert graded_transparent[renderer][2] == transparent[renderer][2]
    assert call("project_action", action="save")["saved"]
    document = json.loads(Path(path).read_text(encoding="utf-8"))
    assert tuple(document["render"][k] for k in ("grade_lift", "grade_gamma", "grade_gain")) == combo
    assert call("project_action", action="open", path=path)["loaded"]
    assert lgg() == combo and render(camera) == graded
    set_lgg()
    assert render(camera) == base and render(camera, True) == transparent

    assert call("set_color_grading", warmth=0.8)["warmth"] == 0.8
    warm = render(camera)
    set_lgg(*combo)
    warm_graded = render(camera)
    assert all(warm_graded[r][0] != warm[r][0] for r in ("standard", "realistic"))
    assert warm_graded["quick"] == warm["quick"]
    set_lgg()
    assert render(camera) == warm

    effect = call("add_camera_effect", camera_save_id=camera, effect="color_correction")
    assert effect["ok"] and effect["effect_save_id"]
    call("set_timeline_values", save_id=effect["effect_save_id"], values={"CAM_FX_SATURATION": 0.6})
    camera_warm = render(camera)
    assert all(camera_warm[r][0] != warm[r][0] for r in ("standard", "realistic"))
    set_lgg(*combo)
    camera_graded = render(camera)
    assert all(camera_graded[r][0] != camera_warm[r][0] for r in ("standard", "realistic"))
    assert camera_graded["quick"] == camera_warm["quick"]
    set_lgg()
    assert render(camera) == camera_warm

    set_lgg(*combo)
    assert call("project_action", action="save")["saved"]
    clone = call("project_action", action="save_as", name="lgg clone", folder=str(root / "clone"))
    assert clone["saved"] and lgg() == combo and render(camera) == camera_graded
    clone_path = Path(clone["path"])
    clone_document = json.loads(clone_path.read_text(encoding="utf-8"))
    for key in ("grade_lift", "grade_gamma", "grade_gain"):
        del clone_document["render"][key]
    clone_path.write_text(json.dumps(clone_document), encoding="utf-8")
    assert call("project_action", action="open", path=str(clone_path))["loaded"]
    assert lgg() == (0, 1, 1) and grade()["warmth"] == 0.8
    assert render(camera) == camera_warm

    set_lgg(*combo)
    call("set_render_settings", preset="balanced.mirender", renderer="standard")
    assert lgg() == combo and grade()["warmth"] == 0.8
    call("project_action", action="new", name="lgg reset", folder=str(root / "reset"))
    assert lgg() == (0, 1, 1) and grade()["warmth"] == 0

print("project LGG: independent swatch math, alpha, neutral and Quick parity, warmth/camera composition, native undo/redo, persistence, legacy defaults and preset independence")
