import argparse
import json
from pathlib import Path
import urllib.request


parser = argparse.ArgumentParser(description="native viewport shadow resize fixture")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--fixture-directory", type=Path, required=True)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert not result.get("isError", False), (name, args, result)
    if raw:
        return result
    return json.loads(result["content"][0]["text"])


assert call("get_app_state")["assets_ready"]
root = opts.fixture_directory.resolve()
folder = root / "project"
folder.mkdir(parents=True, exist_ok=True)
call("project_action", action="new", name="view-shadow", folder=str(folder))
camera = call("create_object", type="camera", name="resize camera")["save_id"]
call("camera_look_at", save_id=camera, pos=[0, -200, 85], target=[0, 0, 15])
for i, (x, y, z, color) in enumerate([(-32, 10, 20, "#B04030"), (22, 35, 18, "#3090B0"),
                                      (4, -12, 10, "#D0A030"), (-8, 58, 25, "#608035")]):
    call("create_object", type="cube", name=f"caster {i}", values={
        "POS_X": x, "POS_Y": y, "POS_Z": z, "SCA_X": 2, "SCA_Y": 2, "SCA_Z": 3, "RGB_MUL": color,
    })
call("create_object", type="cube", name="floor", values={
    "POS_Z": -8, "SCA_X": 12, "SCA_Y": 12, "SCA_Z": 0.5, "RGB_MUL": "#909090",
})
call("create_object", type="point_light", name="resize point", values={
    "POS_X": -25, "POS_Y": -20, "POS_Z": 70, "LIGHT_RANGE": 240,
    "LIGHT_STRENGTH": 3, "LIGHT_COLOR": "#FFB080",
})
call("create_object", type="spot_light", name="resize spot", values={
    "POS_X": 35, "POS_Y": 0, "POS_Z": 100, "ROT_X": 180,
    "LIGHT_RANGE": 240, "LIGHT_STRENGTH": 3, "LIGHT_COLOR": "#80B0FF",
})
call("set_environment", sky_time=45, twilight=False, sky_clouds_show=False,
     ground_show=False, fog_show=False, sunlight_strength=1)
call("set_render_settings", shadows=True, samples=1)
call("set_playback", marker=0, playing=False)
saved = call("project_action", action="save")
path = Path(saved["path"])
assert path.resolve() == (folder / "view-shadow.miproject").resolve(), saved
assert path.is_file() and path.stat().st_size > 0
print("native viewport resize fixture authored", flush=True)
