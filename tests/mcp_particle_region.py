import argparse
import json
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="particle box and path configuration regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def configure(sid, **args):
    return call("configure_particles", save_id=sid, **args)


def settings(sid):
    result = configure(sid)
    assert result.pop("save_id") == sid, result
    return result


def persisted(scene, sid):
    document = json.loads(scene.read_text(encoding="utf-8"))
    timeline = next(t for t in document["timelines"] if t["id"] == sid)
    template = next(t for t in document["templates"] if t["id"] == timeline["temp"])
    return template["particles"]


def check_saved(scene, sid, mode, path, vector, radius):
    particles = persisted(scene, sid)
    assert particles["spawn_region_type"] == mode, particles
    assert particles["spawn_region_box_size"] == [vector[0], vector[2], vector[1]], particles
    assert particles["spawn_region_path_radius"] == radius, particles
    if path is None:
        assert "spawn_region_path" not in particles, particles
    else:
        assert particles["spawn_region_path"] == path, particles


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-particle-region-") as tmp:
    call("project_action", action="new", name="particle-region", folder=tmp)
    path = call("create_object", type="path", name="emission-path")["save_id"]
    cube = call("create_object", type="cube", name="not-a-path")["save_id"]
    spawner = call("create_object", type="particle_spawner", name="emitter")["save_id"]
    call("set_playback", playing=False, marker=0)
    initial = settings(spawner)
    assert {"spawn_region_box_size", "spawn_region_path_save_id", "spawn_region_path_radius"} <= initial.keys(), initial
    saved = call("project_action", action="save")
    assert saved["saved"]
    scene = Path(saved["path"])
    assert not call("get_app_state")["project_changed"]

    def unchanged(expected):
        assert settings(spawner) == expected
        assert not call("get_app_state")["project_changed"]

    unchanged(initial)
    for args in (
        {"spawn_amount": 12, "spawn_region_path_save_id": cube},
        {"spawn_region_cube_size": 99, "spawn_region_box_size": [1, 2]},
        {"spawn_region_use": True, "spawn_region_type": "triangle"},
        {"spawn_region_path_radius": "4"},
    ):
        call("configure_particles", save_id=spawner, error=True, **args)
        unchanged(initial)

    bounded = configure(spawner, spawn_region_box_size=[-1, 2, 3], spawn_region_path_radius=-2)
    assert bounded["spawn_region_box_size"] == [0, 2, 3] and bounded["spawn_region_path_radius"] == 0, bounded
    expected = {
        "spawn_constant": False,
        "spawn_amount": 12,
        "spawn_region_use": True,
        "spawn_region_type": "box",
        "spawn_region_sphere_radius": 3,
        "spawn_region_cube_size": 5,
        "spawn_region_box_size": [12, 23, 34],
        "spawn_region_path_save_id": path,
        "spawn_region_path_radius": 7,
        "destroy_at_time": True,
        "destroy_at_time_seconds": 2.5,
        "destroy_at_amount": True,
        "destroy_at_amount_val": 100,
    }
    assert configure(spawner, **expected) == {"save_id": spawner, **expected}
    assert call("get_app_state")["project_changed"]
    assert settings(spawner) == expected
    assert call("project_action", action="save")["saved"]
    check_saved(scene, spawner, "box", path, [12, 23, 34], 7)
    unchanged(expected)
    assert configure(spawner, **expected) == {"save_id": spawner, **expected}
    unchanged(expected)

    assert call("project_action", action="open", path=str(scene))["loaded"]
    unchanged(expected)
    expected["spawn_region_type"] = "path"
    assert configure(spawner, spawn_region_type="path") == {"save_id": spawner, **expected}
    assert call("get_app_state")["project_changed"]

    before = {t["save_id"] for t in call("list_timelines")["timelines"]}
    call("duplicate_timeline", save_id=spawner)
    after = {t["save_id"] for t in call("list_timelines")["timelines"]}
    assert len(after - before) == 1, (before, after)
    duplicate = next(iter(after - before))
    assert settings(spawner) == settings(duplicate) == expected
    assert call("project_action", action="save")["saved"]
    check_saved(scene, spawner, "path", path, [12, 23, 34], 7)
    check_saved(scene, duplicate, "path", path, [12, 23, 34], 7)
    assert call("project_action", action="open", path=str(scene))["loaded"]
    assert settings(spawner) == settings(duplicate) == expected
    assert not call("get_app_state")["project_changed"]

    expected["spawn_region_path_save_id"] = None
    assert configure(spawner, spawn_region_path_save_id=None) == {"save_id": spawner, **expected}
    assert call("get_app_state")["project_changed"]
    assert call("project_action", action="save")["saved"]
    check_saved(scene, spawner, "path", None, [12, 23, 34], 7)
    assert call("project_action", action="open", path=str(scene))["loaded"]
    unchanged(expected)

print("native particle box dimensions, path linkage/radius, validation, duplicate and persistence verified")
