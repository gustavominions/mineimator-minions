import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import tempfile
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
    assert bool(result.get("isError")) == error, (name, result)
    return result

def call(name, /, **args):
    return json.loads(call_raw(name, args)["content"][0]["text"])

def read():
    return call("get_grade_preset")

def technical():
    values = call("get_color_grading")
    return {k: values[k] for k in ("tonemapper", "exposure", "gamma")}

def render(camera):
    state = call("get_app_state")
    hashes = {}
    for renderer in ("quick", "standard", "realistic"):
        result = call_raw("render_camera_frame", {
            "camera_save_id": camera, "renderer": renderer, "width": 320, "height": 180,
            "samples": 2, "frame": 0, "remove_background": False,
        })
        png = base64.b64decode(result["content"][1]["data"], validate=True)
        assert png[:8] == bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II", png[16:24]) == (320, 180)
        hashes[renderer] = hashlib.sha256(png).hexdigest()
    assert call("get_app_state") == state
    return hashes

def apply(preset, changed, expected):
    reply = call("apply_grade_preset", preset=preset)
    assert reply == {"changed": changed, "preset": expected}, reply
    assert read() == expected

default = {"format": "mineimator-grade", "version": 1, "warmth": 0, "lift": 0,
           "grade_gamma": 1, "gain": 1, "contrast": 1, "contrast_pivot": 0.5,
           "lift_color": "#FFFFFF", "grade_gamma_color": "#FFFFFF", "gain_color": "#FFFFFF"}
a = dict(default, warmth=0.6, lift=0.15, grade_gamma=1.4, gain=0.8, contrast=1.5,
         contrast_pivot=0.25, lift_color="#D08040", grade_gamma_color="#4080D0", gain_color="#80D040")
b = dict(default, warmth=-0.5, lift=-0.1, grade_gamma=0.8, gain=1.2, contrast=0.6,
         contrast_pivot=0.75, lift_color="#30A0D0", grade_gamma_color="#B03080", gain_color="#70C080")

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-grade-preset-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="grade preset", folder=str(root / "source"))
    camera = call("create_object", type="camera", name="preset camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[-140, 0, 8], target=[0, 0, 8])
    call("create_object", type="cube", name="swatch", values={"POS_Z": 8, "RGB_MUL": "#808080"})
    call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, sky_time=45,
         sky_color="#7090A0", twilight=False, brightness=1)
    call("set_color_grading", tonemapper="aces", exposure=1.3, gamma=2.1)
    effect = call("add_camera_effect", camera_save_id=camera, effect="color_correction")
    assert effect["ok"]
    effect_id = effect["effect_save_id"]
    call("set_timeline_values", save_id=effect_id, values={"CAM_FX_SATURATION": 0.6,
                                                          "CAM_FX_CONTRAST": 0.2})
    call("set_playback", marker=0, playing=False)
    saved = call("project_action", action="save")
    assert saved["saved"] and read() == default
    path = saved["path"]
    before_tech = technical()
    before_cam = call("get_timeline", save_id=effect_id)["values"]
    clean = call("get_app_state")
    assert not clean["project_changed"]
    base = render(camera)
    def preserved():
        assert technical() == before_tech
        assert call("get_timeline", save_id=effect_id)["values"] == before_cam

    apply(None, False, default)
    apply(default, False, default)
    assert call("get_app_state") == clean

    invalid = [dict(a, version=2), dict(a, version=True), dict(a, format="other"),
               dict(a, warmth=2), dict(a, lift=True), dict(a, grade_gamma=0),
               dict(a, gain=-0.1), dict(a, contrast=4.1), dict(a, contrast_pivot="0.5"),
               dict(a, gain_color="#GG0000"), dict(a, gain_color="#123"),
               dict(a, exposure=2), dict(a, camera={"saturation": 0.1}),
               {k: v for k, v in a.items() if k != "lift"}, [], "not json", 1]
    for preset in invalid:
        call_raw("apply_grade_preset", {"preset": preset}, error=True)
        assert read() == default and call("get_app_state") == clean
        preserved()
    call_raw("apply_grade_preset", {}, error=True)
    call_raw("apply_grade_preset", {"preset": a, "reset": True}, error=True)
    call_raw("get_grade_preset", {"camera": True}, error=True)
    assert read() == default and call("get_app_state") == clean

    apply(a, True, a)
    image_a = render(camera)
    assert image_a["quick"] == base["quick"]
    assert all(image_a[r] != base[r] for r in ("standard", "realistic"))
    preserved()
    assert call("history_action", action="undo")["ok"] and read() == default
    assert render(camera) == base
    preserved()
    assert call("history_action", action="redo")["ok"] and read() == a
    assert render(camera) == image_a
    preserved()

    assert call("project_action", action="save")["saved"]
    clean = call("get_app_state")
    assert not clean["project_changed"]
    lower = dict(a, lift_color=a["lift_color"].lower(),
                 grade_gamma_color=a["grade_gamma_color"].lower(), gain_color=a["gain_color"].lower())
    apply(lower, False, a)
    assert call("get_app_state") == clean
    apply(b, True, b)
    image_b = render(camera)
    assert image_b["quick"] == base["quick"]
    assert all(image_b[r] != image_a[r] for r in ("standard", "realistic"))
    apply(None, True, default)
    assert render(camera) == base
    assert call("history_action", action="undo")["ok"] and read() == b
    assert render(camera) == image_b
    assert call("history_action", action="undo")["ok"] and read() == a
    assert render(camera) == image_a
    assert call("history_action", action="redo")["ok"] and read() == b
    assert call("history_action", action="redo")["ok"] and read() == default
    assert render(camera) == base
    preserved()

    call("set_render_settings", preset="balanced.mirender", renderer="standard")
    before_tech = technical()
    apply(a, True, a)
    preserved()
    assert call("history_action", action="undo")["ok"] and read() == default
    preserved()
    assert call("history_action", action="redo")["ok"] and read() == a
    preserved()
    image_preset = render(camera)
    saved = call("project_action", action="save")
    assert saved["saved"]
    exported = read()
    assert exported == a
    doc = json.loads(Path(path).read_text(encoding="utf-8"))
    assert doc["render"]["grade_contrast"] == a["contrast"] and doc["render"]["grade_pivot"] == a["contrast_pivot"]
    assert call("project_action", action="open", path=path)["loaded"]
    assert read() == a and render(camera) == image_preset
    preserved()
    clone = call("project_action", action="save_as", name="grade clone", folder=str(root / "clone"))
    assert clone["saved"] and read() == a and render(camera) == image_preset
    assert call("project_action", action="open", path=clone["path"])["loaded"]
    assert read() == a and render(camera) == image_preset

    grade_file=root/"creative.migrade"
    clean=call("get_app_state")
    result=call("export_grade_preset", output_path=str(grade_file))
    assert result=={"saved":True,"path":result["path"],"preset":a}
    assert Path(result["path"]).resolve()==grade_file.resolve()
    grade_bytes=grade_file.read_bytes()
    assert json.loads(grade_bytes)==a and call("get_app_state")==clean
    copy_file=root/"creative-copy.migrade"
    call("export_grade_preset", output_path=str(copy_file))
    assert copy_file.read_bytes()==grade_bytes
    for bad in (grade_file,root/"wrong.json",root/"missing"/"x.migrade",Path("relative.migrade")):
        call_raw("export_grade_preset", {"output_path":str(bad)}, error=True)
        assert grade_file.read_bytes()==grade_bytes and call("get_app_state")==clean
    assert not (root/"wrong.json").exists() and not (root/"missing").exists()
    assert call("import_grade_preset", path=str(grade_file))=={"changed":False,"preset":a}
    for filename,data in {
        "malformed.migrade":b"{broken",
        "large.migrade":b" "*4097,
        "invalid-utf8.migrade":b"\xff\xfe",
        "future.migrade":json.dumps(dict(a,version=2)).encode(),
        "invalid-values.migrade":json.dumps(dict(a,warmth=2)).encode(),
        "wrong.json":grade_bytes,
    }.items():
        bad=root/filename
        bad.write_bytes(data)
        call_raw("import_grade_preset", {"path":str(bad)}, error=True)
        assert read()==a and call("get_app_state")==clean
    for bad in (root/"absent.migrade",Path("relative.migrade")):
        call_raw("import_grade_preset", {"path":str(bad)}, error=True)
        assert read()==a and call("get_app_state")==clean
    apply(b,True,b)
    assert call("import_grade_preset", path=str(grade_file))=={"changed":True,"preset":a}
    assert render(camera)==image_preset
    preserved()
    assert call("history_action", action="undo")["ok"] and read()==b
    assert call("history_action", action="redo")["ok"] and read()==a
    preserved()
    saved=call("project_action", action="save")
    assert call("project_action", action="open", path=saved["path"])["loaded"]
    assert read()==a and render(camera)==image_preset and grade_file.read_bytes()==grade_bytes
    preserved()

    bom_file = root / "bom.migrade"
    bom_bytes = b"\xef\xbb\xbf" + grade_bytes
    bom_file.write_bytes(bom_bytes)
    apply(b,True,b)
    assert call("import_grade_preset",path=str(bom_file))=={"changed":True,"preset":a}
    assert render(camera)==image_preset
    preserved()
    assert call("history_action",action="undo")["ok"] and read()==b
    assert call("history_action",action="redo")["ok"] and read()==a
    saved=call("project_action",action="save")
    assert saved["saved"] and call("project_action",action="open",path=saved["path"])["loaded"]
    assert read()==a and render(camera)==image_preset and bom_file.read_bytes()==bom_bytes
    preserved()
    clean_bom=call("get_app_state")
    for name,data in (("double-bom.migrade",b"\xef\xbb\xbf"+bom_bytes),
                      ("invalid-bom.migrade",b"\xef\xbb\xbf\xff"),
                      ("oversize-bom.migrade",b"\xef\xbb\xbf"+b" "*4094)):
        bad=root/name
        bad.write_bytes(data)
        call_raw("import_grade_preset",{"path":str(bad)},error=True)
        assert call("get_app_state")==clean_bom and read()==a
    print("native grade BOM import strict bytes exact render and persistence passed",flush=True)

    call("project_action", action="new", name="grade target", folder=str(root / "target"))
    assert read() == default
    call("set_color_grading", tonemapper="aces", exposure=0.7, gamma=2.4)
    before_tech = technical()
    apply(exported, True, a)
    assert technical() == before_tech
    assert call("history_action", action="undo")["ok"] and read() == default
    assert technical() == before_tech
    assert call("import_grade_preset",path=str(grade_file))=={"changed":True,"preset":a}
    assert technical()==before_tech and grade_file.read_bytes()==grade_bytes
    assert call("history_action", action="undo")["ok"] and read()==default
    assert technical()==before_tech

print("native creative grade file canonical export/import, exact render, one undo and cross-project reuse passed")
print("creative grade preset: strict versioned snapshot, one undo/redo, reset/no-op, native render, technical and camera isolation, save/reopen and cross-project reuse")
