import argparse
import base64
import hashlib
import json
from pathlib import Path
import time
import urllib.request

parser = argparse.ArgumentParser(description="native disabled mirror persistence regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "mirror-project"
assert not folder.exists(), folder
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=120) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])


def ready(path=None):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        state = call("get_app_state")
        if (state["assets_ready"] and not state["window_state"]
                and Path(state["project_folder"]).resolve() == folder
                and (path is None or Path(state["project_file"]).resolve() == path)):
            return state
        time.sleep(0.1)
    raise AssertionError(("editor not ready", state))


def obj(kind, name, **values):
    return call("create_object", type=kind, name=name, values=values)["save_id"]


def mirror(sid, enabled=None, **settings):
    if enabled is None:
        return call("get_timeline", save_id=sid)
    return call("set_planar_mirror", save_id=sid, enabled=enabled, **settings)


def material(row):
    assert row["planar_mirror"], row
    settings = row["planar_mirror_settings"]
    return (settings["mix"], settings["roughness"], settings["tint"].lower())


def disk_mirror(doc, sid):
    row = next(row for row in doc["timelines"] if row["id"] == sid)
    return {key: row[key] for key in row if key.startswith("planar_mirror")}


def save():
    result = call("project_action", action="save")
    assert result["saved"], result
    path = Path(result["path"]).resolve()
    assert path.is_file() and path.is_relative_to(folder), path
    return path, path.read_bytes()


def frames(camera, label):
    hashes = {}
    for mode in ("standard", "realistic"):
        result = call("render_camera_frame", raw=True, camera_save_id=camera, frame=0,
                      renderer=mode, width=192, height=128, samples=2)
        data = base64.b64decode(result["content"][1]["data"], validate=True)
        assert data[:8] == b"\x89PNG\r\n\x1a\n" and len(data) > 256, mode
        (root / f"{label}-{mode}.png").write_bytes(data)
        hashes[mode] = hashlib.sha256(data).hexdigest()
    return hashes


call("project_action", action="new", name="mirror-project", folder=str(folder))
ready()
camera = obj("camera", "camera", POS_X=-80, POS_Z=20, ROT_Z=90)
subject = obj("cube", "subject", POS_Z=8, RGB_MUL="#d04020")
call("set_environment", ground_show=False, sky_clouds_show=False)
custom = obj("surface", "authored mirror", POS_X=12, POS_Y=0, POS_Z=0, SCA_X=2, SCA_Y=2)
enabled = obj("surface", "enabled control", POS_X=12, POS_Y=36, POS_Z=0)
default = obj("surface", "never enabled", POS_X=12, POS_Y=-36, POS_Z=0)
toggle = obj("surface", "default toggled", POS_X=32, POS_Z=0)
separate = obj("surface", "disabled authored directly", POS_X=36, POS_Z=0)
call("set_playback", marker=0, playing=False)
call("select_timelines", save_ids=[subject])
selection = call("get_app_state")["selected_save_ids"]

def assert_selection():
    assert call("get_app_state")["selected_save_ids"] == selection

assert not mirror(default)["planar_mirror"]
assert material(mirror(toggle, True)) == (0.85, 0.05, "#ffffff")
assert not mirror(toggle, False)["planar_mirror"]
expected = (0.25, 0.375, "#204060")
control = (0.5, 0.125, "#c06030")
direct = (0.625, 0.75, "#3080c0")
assert material(mirror(custom, True, mix=expected[0], roughness=expected[1], tint=expected[2])) == expected
assert material(mirror(enabled, True, mix=control[0], roughness=control[1], tint=control[2])) == control
assert not mirror(separate, False, mix=direct[0], roughness=direct[1], tint=direct[2])["planar_mirror"]
assert material(mirror(separate, True)) == direct
assert not mirror(separate, False)["planar_mirror"]
assert_selection()
enabled_before = frames(camera, "enabled-before")
assert not mirror(custom, False)["planar_mirror"]
call("history_action", action="undo")
assert material(mirror(custom)) == expected
call("history_action", action="redo")
assert not mirror(custom)["planar_mirror"]
assert material(mirror(custom, True)) == expected
assert not mirror(custom, False)["planar_mirror"]
assert_selection()
disabled_before = frames(camera, "disabled-before")
path, source = save()
doc = json.loads(source)
assert disk_mirror(doc, default) == {} and disk_mirror(doc, toggle) == {}
control_disk = disk_mirror(doc, enabled)
assert control_disk["planar_mirror"] is True and control_disk["planar_mirror_mix"] == control[0] and control_disk["planar_mirror_roughness"] == control[1], control_disk
disk_custom = disk_mirror(doc, custom)
disk_direct = disk_mirror(doc, separate)
(root / "source.json").write_bytes(source)
assert not call("get_app_state")["project_changed"]
print("native disabled mirror retained authored values before save, default omission and enabled control verified", flush=True)

assert call("project_action", action="open", path=str(path))["loaded"]
state = ready(path)
assert not state["project_changed"] and path.read_bytes() == source
assert not mirror(custom)["planar_mirror"] and not mirror(separate)["planar_mirror"]
assert not mirror(default)["planar_mirror"] and not mirror(toggle)["planar_mirror"]
assert material(mirror(enabled)) == control
disabled_after = frames(camera, "disabled-after")
assert disabled_after == disabled_before, (disabled_after, disabled_before)
call("select_timelines", save_ids=[subject])
selection = call("get_app_state")["selected_save_ids"]
actual = material(mirror(custom, True))
assert material(mirror(custom, True)) == actual
call("history_action", action="undo")
assert not mirror(custom)["planar_mirror"], "same-value enable added an undo entry"
call("history_action", action="redo")
assert material(mirror(custom)) == actual
enabled_after = frames(camera, "enabled-after")
assert not mirror(custom, False)["planar_mirror"]
actual_direct = material(mirror(separate, True))
assert not mirror(separate, False)["planar_mirror"]
assert_selection()
assert material(mirror(default, True)) == (0.85, 0.05, "#ffffff")
assert not mirror(default, False)["planar_mirror"]
assert material(mirror(toggle, True)) == (0.85, 0.05, "#ffffff")
assert not mirror(toggle, False)["planar_mirror"]
assert_selection()
path2, after = save()
assert path2 == path
doc2 = json.loads(after)
assert disk_mirror(doc2, default) == {} and disk_mirror(doc2, toggle) == {}
assert disk_mirror(doc2, enabled) == control_disk
assert disk_mirror(doc2, custom) == disk_custom and disk_mirror(doc2, separate) == disk_direct
path3, after2 = save()
assert path3 == path and after2 == after and not call("get_app_state")["project_changed"]
(root / "reopened.json").write_bytes(after)
expected_keys = {"planar_mirror", "planar_mirror_mix", "planar_mirror_roughness", "planar_mirror_tint"}
def latent_exact(row, settings):
    return (set(row) == expected_keys and row["planar_mirror"] is False
            and row["planar_mirror_mix"] == settings[0]
            and row["planar_mirror_roughness"] == settings[1]
            and isinstance(row["planar_mirror_tint"], str))

full_json = doc2 == doc
report = {"disk_custom": disk_custom, "disk_direct": disk_direct,
          "actual": actual, "actual_direct": actual_direct, "expected": expected, "expected_direct": direct,
          "enabled_control": control_disk, "disabled_frames": disabled_before,
          "enabled_before": enabled_before, "enabled_after": enabled_after,
          "default_omitted": True, "second_bytes": after2 == after, "full_json": full_json}
(root / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
print("MIRROR_PERSISTENCE", json.dumps(report, sort_keys=True), flush=True)
assert full_json, "ordinary project fields changed on roundtrip"
assert latent_exact(disk_custom, expected) and latent_exact(disk_direct, direct) and actual == expected and actual_direct == direct and enabled_before == enabled_after, "disabled mirror lost authored values on save/reopen"
print("native disabled mirror authored fields, no-op history, exact frames and canonical reopen verified", flush=True)
