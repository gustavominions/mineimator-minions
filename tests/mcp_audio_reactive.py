import argparse
import json
import math
from pathlib import Path
import shutil
import struct
import tempfile
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="native audio-reactive matrix and durable-reference regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--fixture-directory", type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
rate = 44100
tempo = 20
samples = 35280
trim = 0.55
pitch = 2
tail = 0.8
volume = 0.6
begin = 3


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        response = json.load(response)
    assert "error" not in response, response
    result = response["result"]
    assert result.get("isError", False) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def tone(path, amplitudes):
    pcm = [round(amplitudes[i // 8820] * math.sin(2 * math.pi * 1000 * i / rate)) for i in range(samples)]
    with wave.open(str(path), "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(b"".join(struct.pack("<hh", v, v) for v in pcm))
    return pcm


def ready(filename):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        app = call("get_app_state")
        matches = [r for r in call("list_resources")["resources"] if r["filename"] == filename]
        if app["assets_ready"] and not app["window_state"] and len(matches) == 1 and matches[0]["ready"]:
            return matches[0]
        time.sleep(0.15)
    raise AssertionError(("sound not ready", filename))


def amp(pcm, center):
    if center < 0 or center >= len(pcm):
        return 0
    start = max(0, center - 256)
    end = min(len(pcm), start + 512)
    return min(1, math.sqrt(sum((v / 32768) ** 2 for v in pcm[start:end]) / (end - start)) * 1.41421356)


def band_amp(pcm, center, lo, hi):
    if center < 0 or center >= len(pcm):
        return 0
    start = max(0, center - 256)
    window = pcm[start:min(len(pcm), start + 512)]
    magnitudes = []
    for n in range(4):
        freq = lo * (hi / lo) ** (n / 3)
        real = sum(v / 32768 * math.cos(2 * math.pi * freq * i / rate) for i, v in enumerate(window))
        imag = sum(v / 32768 * math.sin(2 * math.pi * freq * i / rate) for i, v in enumerate(window))
        magnitudes.append(math.hypot(real, imag) / len(window))
    return min(1, sum(magnitudes))


def track_amp(pcm, marker):
    elapsed = (marker - begin) / tempo
    if elapsed < 0:
        return 0
    progress = round(trim * rate) + round(elapsed * rate)
    if (progress - round(tail * rate)) * pitch >= samples:
        return 0
    source = int(progress * pitch) % samples
    return amp(pcm, source) * volume


def direct_amp(pcm, marker):
    return amp(pcm, round(marker / tempo * rate))


def by_name(name):
    return call("get_timeline", name=name)["save_id"]


def modifier(owner):
    result = call("list_modifiers", save_id=owner)["modifiers"]
    assert len(result) == 1 and result[0]["modifier"] == "audio_reactive", result
    return result[0]["save_id"]


def source_ref(mod):
    values = {k.lower(): v for k, v in call("get_timeline", save_id=mod)["values"].items()}
    return values.get("modifier_audio_source")


def world_z(owner):
    return call("get_timeline", save_id=owner)["world_pos"][2]


def same(actual, expected, label):
    assert math.isclose(actual, expected, rel_tol=0, abs_tol=2e-5), (label, actual, expected)


def seek(marker, track_cube, direct_cube, track_pcm, direct_pcm, enabled=True):
    state = call("set_playback", marker=marker, playing=False)
    assert state["timeline_marker"] == marker, state
    same(world_z(track_cube), 4 * track_amp(track_pcm, marker) if enabled else 0, ("track", marker))
    same(world_z(direct_cube), 4 * direct_amp(direct_pcm, marker), ("direct", marker))


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-reactive-") as tmp:
    root = Path(tmp)
    a = tone(root / "track-tone.wav", (3000, 12000, 20000, 6000))
    b = tone(root / "direct-tone.wav", (16000, 4000, 11000, 19000))
    project = root / "project"
    call("project_action", action="new", name="audio-reactive", folder=str(project))
    call("set_playback", tempo=tempo)
    ra = ready(call("import_asset", path=str(root / "track-tone.wav"), type="sound")["filename"])
    rb = ready(call("import_asset", path=str(root / "direct-tone.wav"), type="sound")["filename"])
    track = call("create_object", type="audio_track", name="reactive-source-track")["save_id"]
    call("add_keyframe", save_id=track, frame=begin, values={
        "sound_obj": ra["save_id"], "sound_pitch": pitch, "sound_start": trim,
        "sound_end": tail, "sound_volume": volume,
    })
    track_cube = call("create_object", type="cube", name="track-reactive-cube",
                      values={"pos_x": 0, "pos_y": 0, "pos_z": 0})["save_id"]
    direct_cube = call("create_object", type="cube", name="direct-reactive-cube",
                       values={"pos_x": 0, "pos_y": 0, "pos_z": 0})["save_id"]
    switch_cube = call("create_object", type="cube", name="switch-reactive-cube",
                       values={"pos_x": 0, "pos_y": 0, "pos_z": 0})["save_id"]
    # Extend the ordinary timeline beyond both clips for the exclusive-end seeks.
    camera = call("create_object", type="camera")["save_id"]
    call("add_keyframe", save_id=camera, frame=20)
    for owner, source in ((track_cube, track), (direct_cube, rb["save_id"])):
        result = call("add_modifier", save_id=owner, modifier="audio_reactive", values={
            "modifier_audio_reactive": True, "modifier_audio_source": source,
            "modifier_audio_mode": "overall", "modifier_audio_response_mode": "pulse",
            "modifier_audio_strength": 1,
        })
        assert result["modifier_save_id"] and source_ref(result["modifier_save_id"]) == source, result
    track_mod, direct_mod = modifier(track_cube), modifier(direct_cube)
    switch_mod = call("add_modifier", save_id=switch_cube, modifier="audio_reactive",
                      values={"modifier_audio_source": track})["modifier_save_id"]
    call("add_keyframe", save_id=switch_mod, frame=0, values={"modifier_audio_source": track})
    call("add_keyframe", save_id=switch_mod, frame=10, values={"modifier_audio_source": rb["save_id"]})
    for marker in (5, 9, 10, 13, 5):
        call("set_playback", marker=marker)
        same(world_z(switch_cube), 4 * (track_amp(a, marker) if marker < 10 else direct_amp(b, marker)),
             ("keyed source hold", marker))
    call("set_timeline_values", save_id=track_mod, values={"modifier_audio_source": direct_cube}, error=True)
    assert source_ref(track_mod) == track
    for marker in (0, 2, 3, 5, 8, 9, 13, 16, 17, 5, 3, 16, 5, 5):
        seek(marker, track_cube, direct_cube, a, b)
    # Compare native frequency response to an independent direct DFT at audible pitch.
    marker = 5
    call("set_playback", marker=marker, playing=False)
    progress = round(trim * rate) + round((marker - begin) / tempo * rate)
    source = int(progress * pitch) % samples
    for lo, hi in ((1800, 2200), (350, 550), (900, 1100)):
        call("set_timeline_values", save_id=track_mod, values={
            "modifier_audio_mode": "frequency",
            "modifier_audio_freq_min": lo,
            "modifier_audio_freq_max": hi,
        })
        call("set_playback", marker=marker, playing=False)
        same(world_z(track_cube), 4 * band_amp(a, source, lo / pitch, hi / pitch) * volume,
             ("pitched frequency and same-marker dirty recompute", lo, hi))
    call("set_timeline_values", save_id=track_mod, values={"modifier_audio_mode": "overall"})
    seek(marker, track_cube, direct_cube, a, b)
    saved = Path(call("project_action", action="save")["path"])
    document = json.loads(saved.read_text(encoding="utf-8"))
    mod_records = [t for t in document["timelines"] if t["id"] in (track_mod, direct_mod)]
    assert len(mod_records) == 2
    def source_fields(record):
        if record.get("animated", False):
            assert "current_values" not in record and record["keyframes"], record
            maps = [record.get("default_values", {}), *record["keyframes"].values()]
        else:
            maps = [record.get("default_values", {}), record.get("current_values", {})]
        return [(values, k) for values in maps for k in values if k.lower() == "modifier_audio_source"]

    for record, expected in ((next(t for t in mod_records if t["id"] == track_mod), track),
                             (next(t for t in mod_records if t["id"] == direct_mod), rb["save_id"])):
        fields = source_fields(record)
        assert fields and any(values[key] == expected for values, key in fields), record
        assert all(values[key] in (None, expected) for values, key in fields), record
    assert call("project_action", action="open", path=str(saved))["loaded"]
    ra = ready(ra["filename"])
    rb = ready(rb["filename"])
    track = by_name("reactive-source-track")
    track_cube, direct_cube = by_name("track-reactive-cube"), by_name("direct-reactive-cube")
    track_mod, direct_mod = modifier(track_cube), modifier(direct_cube)
    assert source_ref(track_mod) == track and source_ref(direct_mod) == rb["save_id"]
    switch_cube = by_name("switch-reactive-cube")
    switch_mod = modifier(switch_cube)
    for marker in (5, 9, 10, 13, 5):
        call("set_playback", marker=marker)
        same(world_z(switch_cube), 4 * (track_amp(a, marker) if marker < 10 else direct_amp(b, marker)),
             ("reopened keyed source hold", marker))
    for marker in (3, 5, 9, 16, 5):
        seek(marker, track_cube, direct_cube, a, b)

    def authored_keys(timeline):
        return [{k: v for k, v in key.items() if k != "selected"}
                for key in call("get_timeline", save_id=timeline)["keyframes"]]
    original_track_keys = authored_keys(track_mod)
    original_switch_keys = authored_keys(switch_mod)
    call("delete_timeline", save_id=track)
    assert source_ref(track_mod) is None
    seek(5, track_cube, direct_cube, a, b, enabled=False)
    call("history_action", action="undo")
    track = by_name("reactive-source-track")
    actual = call("get_timeline", save_id=track_mod)
    assert source_ref(track_mod) == track, ("undo current binding", track, actual["values"], actual["keyframes"])
    assert authored_keys(track_mod) == original_track_keys, ("undo track keys", original_track_keys, actual["keyframes"])
    switch_after = authored_keys(switch_mod)
    assert switch_after == original_switch_keys, ("undo switched keys", original_switch_keys, switch_after)
    seek(5, track_cube, direct_cube, a, b)
    call("history_action", action="redo")
    assert source_ref(track_mod) is None
    seek(5, track_cube, direct_cube, a, b, enabled=False)
    call("history_action", action="undo")
    assert source_ref(track_mod) == by_name("reactive-source-track")
    seek(5, track_cube, direct_cube, a, b)

    saved = Path(call("project_action", action="save")["path"])
    if opts.fixture_directory:
        assert not opts.fixture_directory.exists()
        shutil.copytree(project, opts.fixture_directory)
        print("native reactive resource deletion fixture saved", flush=True)

    # Old versions wrote a runtime numeric ID instead of the stable save ID.
    legacy = root / "legacy"
    shutil.copytree(project, legacy)
    old_file = legacy / saved.name
    document = json.loads(old_file.read_text(encoding="utf-8"))
    for record in document["timelines"]:
        if record["id"] not in (track_mod, direct_mod):
            continue
        fields = source_fields(record)
        assert fields, record
        for values, key in fields:
            values[key] = rb["id"] if record["id"] == direct_mod else direct_cube
    old_file.write_text(json.dumps(document), encoding="utf-8")
    assert call("project_action", action="open", path=str(old_file))["loaded"]
    ready(ra["filename"])
    ready(rb["filename"])
    track_cube, direct_cube = by_name("track-reactive-cube"), by_name("direct-reactive-cube")
    assert source_ref(modifier(track_cube)) is None and source_ref(modifier(direct_cube)) is None
    call("set_playback", marker=5, playing=False)
    same(world_z(track_cube), 0, "wrong-type saved source cleared")
    same(world_z(direct_cube), 0, "raw runtime source cleared")
    print("native audio-reactive matrix phase, durable sources, track deletion history and legacy clearing passed")
