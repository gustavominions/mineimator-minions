import argparse
import hashlib
import json
from pathlib import Path
import statistics
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="same-build native modifier evaluation parity and ABBA benchmark")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--rigs", type=int, default=24)
opts = parser.parse_args()
assert 8 <= opts.rigs <= 64
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    body = {"jsonrpc": "2.0", "id": rid, "method": "tools/call",
            "params": {"name": name, "arguments": args}}
    req = urllib.request.Request(url, json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert reply.get("id") == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])


def timelines():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def sample(marker, reference):
    result = call("set_playback", marker=marker, playing=False, qa_modifier_reference=reference)
    assert result["modifier_calls"] > 0 and result["modifier_ns"] > 0 and result["native_ns"] > 0, result
    assert len(result["digest"]) == 64
    return result


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-modifier-bench-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="modifier-bench", folder=tmp)
    ik = []
    for i in range(opts.rigs):
        before = timelines()
        rig = call("create_object", type="character", name=f"rig {i}")["save_id"]
        parts = [sid for sid in timelines() if sid not in before and sid != rig]
        capabilities = {sid: call("configure_ik", save_id=sid) for sid in parts}
        limb = next(sid for sid, cap in capabilities.items() if cap["ik_supported"])
        bend = next(sid for sid, cap in capabilities.items() if cap["bend_ik_supported"])
        x, y = (i % 6) * 32, (i // 6) * 32
        call("set_timeline_values", save_id=rig, values={"POS_X": x, "POS_Y": y})
        target = call("create_object", type="cube", name=f"target {i}")["save_id"]
        for frame, delta in ((0, 0), (20, 9)):
            call("add_keyframe", save_id=target, frame=frame,
                 values={"POS_X": x + 12 + delta, "POS_Y": y + 4, "POS_Z": 13 + delta})
            result = call("configure_ik", save_id=limb, frame=frame, ik_target_save_id=target,
                          ik_blend=0.5 + delta / 20)
            call("configure_ik", save_id=bend, frame=frame, bend_ik_target_save_id=target,
                 bend_ik_influence=0.4 + delta / 20)
        ik.append((limb, result["ik_modifier_save_id"], target))
        call("add_modifier", save_id=target, modifier="frameskip",
             values={"MODIFIER_FRAMESKIP": True, "MODIFIER_FRAMESKIP_VALUE": 2})
        helper = call("create_object", type="cube", name=f"follower {i}")["save_id"]
        call("add_modifier", save_id=helper, modifier="copy_pos",
             values={"POS_TARGET": target, "COPY_POS_BLEND": 0.7})
        call("add_modifier", save_id=helper, modifier="look_at",
             values={"LOOK_AT_TARGET": rig, "LOOK_AT_BLEND": 0.5})
    camera = call("create_object", type="camera", name="camera")["save_id"]
    call("camera_look_at", save_id=camera, pos=[90, -220, 130], target=[80, 50, 16])
    call("project_action", action="save")
    count = len(timelines())
    print(f"{opts.rigs} native rigs, {count} timelines", flush=True)

    def render(reference, label):
        sample(10, reference)
        path = root / (label + ".png")
        call("render_camera_frame", raw=True, camera_save_id=camera, frame=10,
             width=160, height=90, renderer="standard", save_path=str(path))
        data = path.read_bytes()
        assert data[:8] == b"\x89PNG\r\n\x1a\n" and len(data) > 100
        return hashlib.sha256(data).hexdigest()

    markers = list(range(21)) + list(range(19, -1, -1))
    for reference in (True, False):
        for marker in markers[:5]:
            sample(marker, reference)
    results = []
    baseline = None
    image_hash = None
    for group in range(3):
        for reference in (True, False, False, True):
            sample(0, reference)
            samples = [sample(marker, reference) for marker in markers]
            digests = [s["digest"] for s in samples]
            if baseline is None:
                baseline = digests
            assert digests == baseline, (group, reference)
            image = render(reference, f"render-{group}-{len(results)}")
            if image_hash is None:
                image_hash = image
            assert image == image_hash, (group, reference, image)
            row = {"reference": reference,
                   "native_ms": sum(s["native_ns"] for s in samples) / 1e6,
                   "modifier_ms": sum(s["modifier_ns"] for s in samples) / 1e6,
                   "modifier_calls": sum(s["modifier_calls"] for s in samples)}
            results.append(row)
            print(json.dumps(row), flush=True)

    limb, modifier, target = ik[0]
    for hidden in (True, False):
        call("set_timeline_flags", save_id=modifier, hide=hidden)
        a, b = sample(10, True), sample(10, False)
        assert a["digest"] == b["digest"], hidden
        value = call("get_timeline", save_id=limb)["values"].get("IK_TARGET")
        assert value is None if hidden else value == target, (hidden, value)
    call("delete_timeline", save_id=modifier)
    a, b = sample(10, True), sample(10, False)
    assert a["digest"] == b["digest"]
    assert call("get_timeline", save_id=limb)["values"].get("IK_TARGET") is None
    output = {"timelines": count, "rigs": opts.rigs, "markers": len(markers), "png_sha256": image_hash}
    for metric in ("native_ms", "modifier_ms"):
        old = statistics.median([r[metric] for r in results if r["reference"]])
        new = statistics.median([r[metric] for r in results if not r["reference"]])
        output[metric] = {"reference": old, "optimized": new, "speedup": old / new}
    print(json.dumps(output), flush=True)
    print("native modifier ABBA exact timeline values, matrices, PNG and hide/delete reset passed")
