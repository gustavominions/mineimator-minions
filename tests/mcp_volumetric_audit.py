import argparse
import base64
import json
import tempfile
import urllib.request
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
opts = parser.parse_args()

url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(
        url,
        json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                    "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=240) as resp:
        reply = json.load(resp)
    assert "error" not in reply, reply
    res = reply["result"]
    if error:
        assert res.get("isError", False), (name, res)
        return res
    assert not res.get("isError", False), (name, res)
    if raw:
        return res
    return json.loads(res["content"][0]["text"])


def render_with_scopes(cam, renderer="standard"):
    raw = call("render_camera_frame", raw=True, camera_save_id=cam, renderer=renderer,
               width=160, height=90, frame=0, samples=2, scopes=True)
    meta = json.loads(raw["content"][0]["text"])
    return raw["content"][1]["data"], meta["scopes"]


with tempfile.TemporaryDirectory(prefix="minions-volumetric-audit-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="volumetric-audit", folder=str(root / "proj"))

    # Backdrop cube + camera
    backdrop = call("create_object", type="cube", name="backdrop",
                    values={"POS_X": 0, "POS_Y": 90, "POS_Z": 16, "SCA_X": 14, "SCA_Y": 0.5, "SCA_Z": 8})["save_id"]
    cam = call("create_object", type="camera", name="vol_cam")["save_id"]
    call("camera_look_at", save_id=cam, pos=[0, -80, 20], target=[0, 90, 16])

    # 1. Negative control: fog off vs fog on
    call("set_environment", fog_show=False, sky_clouds_show=False)
    img_no_fog, scopes_no_fog = render_with_scopes(cam, "standard")
    call("set_environment", fog_show=True, fog_distance=180, fog_size=100, fog_color="#446688")
    img_fog, scopes_fog = render_with_scopes(cam, "standard")
    assert img_fog != img_no_fog, "fog_show=True produced identical pixels to fog_show=False"
    # Restore fog off -> exact neutral parity
    call("set_environment", fog_show=False)
    img_restored, _ = render_with_scopes(cam, "standard")
    assert img_restored == img_no_fog, "fog_show=False did not restore exact neutral pixels"
    print("1. fog neutral parity (off -> on -> off) verified", flush=True)

    # 2. Light contribution in fog + two colored lights (warm vs cool)
    call("set_environment", fog_show=True, fog_distance=220, fog_size=120, fog_color="#182028")
    spot = call("create_object", type="point_light", name="beam_light",
                values={"POS_X": 0, "POS_Y": 40, "POS_Z": 24, "LIGHT_STRENGTH": 0.0, "LIGHT_RANGE": 260})["save_id"]
    img_dark, _ = render_with_scopes(cam, "standard")

    call("set_timeline_values", save_id=spot, values={"LIGHT_STRENGTH": 3.0})
    call("set_light_temperature", save_id=spot, kelvin=2700)
    img_warm, scopes_warm = render_with_scopes(cam, "standard")
    assert img_warm != img_dark, "active light did not affect fogged scene"

    call("set_light_temperature", save_id=spot, kelvin=12000)
    img_cool, scopes_cool = render_with_scopes(cam, "standard")
    assert img_cool != img_warm, "warm vs cool light temperature produced identical pixels"
    assert scopes_warm["vectorscope"]["mean_cr"] > scopes_cool["vectorscope"]["mean_cr"], (scopes_warm["vectorscope"], scopes_cool["vectorscope"])
    print("2. light off/on and warm vs cool chroma in fog verified", flush=True)

    # 3. Opaque wall occlusion test between light/backdrop and camera
    occluder = call("create_object", type="cube", name="opaque_wall",
                    values={"POS_X": 0, "POS_Y": 10, "POS_Z": 20, "SCA_X": 4, "SCA_Y": 0.5, "SCA_Z": 4})["save_id"]
    img_occluded, _ = render_with_scopes(cam, "standard")
    assert img_occluded != img_cool, "opaque occluder had no visible effect"
    call("delete_timeline", save_id=occluder)
    img_unoccluded, _ = render_with_scopes(cam, "standard")
    assert img_unoccluded == img_cool, "deleting occluder did not restore exact unoccluded image"
    print("3. opaque wall occlusion and exact removal restore verified", flush=True)

print("VOLUMETRIC AUDIT PASSED 100%!", flush=True)
