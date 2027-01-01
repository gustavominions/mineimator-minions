import argparse
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import wave

parser = argparse.ArgumentParser(description="native typed audio clip and waveform regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
rate = 44100


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        response = json.load(response)
    assert "error" not in response, response
    result = response["result"]
    assert result.get("isError", False) == error, (name, args, result)
    return result if error else json.loads(result["content"][0]["text"])


def write_pcm(path, samples):
    with wave.open(str(path), "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(b"".join(struct.pack("<hh", *pair) for pair in samples))


def tone(path, count, frequency):
    samples = [(round(12000 * math.sin(2 * math.pi * frequency * i / rate)),
                round(-8000 * math.sin(2 * math.pi * frequency * i / rate))) for i in range(count)]
    write_pcm(path, samples)
    return samples


def ready(filename):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        app = call("get_app_state")
        matches = [r for r in call("list_resources")["resources"] if r["filename"] == filename]
        if app["assets_ready"] and not app["window_state"] and len(matches) == 1 and matches[0]["ready"]:
            return matches[0]["save_id"]
        time.sleep(0.15)
    raise AssertionError(("sound resource did not become ready", filename))


def waveform(sid, samples, filename):
    bucket = 441
    count = math.ceil(len(samples) / bucket)
    expected = []
    for i in range(0, len(samples), bucket):
        values = [0] + [v for pair in samples[i:i+bucket] for v in pair]
        expected.append([min(values) / 32767, max(values) / 32767])
    peaks = []
    offset = 0
    while offset is not None:
        page = call("get_audio_waveform", resource_save_id=sid, offset=offset, limit=2)
        assert page["resource_save_id"] == sid and page["filename"] == filename, page
        assert page["sample_rate"] == rate and page["samples"] == len(samples), page
        assert page["bucket_samples"] == bucket and page["bucket_count"] == count, page
        assert page["offset"] == offset and page["duration_seconds"] == len(samples) / rate, page
        assert 1 <= len(page["peaks"]) <= 2, page
        peaks.extend(page["peaks"])
        offset = page["next_offset"]
    assert len(peaks) == len(expected), peaks
    for actual, pair in zip(peaks, expected):
        assert len(actual) == 2 and all(math.isclose(a, b, rel_tol=0, abs_tol=1e-10) for a, b in zip(actual, pair)), (actual, pair)
    eof = call("get_audio_waveform", resource_save_id=sid, offset=count, limit=1)
    assert eof["peaks"] == [] and eof["next_offset"] is None, eof
    call("get_audio_waveform", resource_save_id=sid, offset=count + 1, error=True)
    call("get_audio_waveform", resource_save_id=sid, limit=0, error=True)


def inspect(audio):
    return call("configure_audio_clip", save_id=audio, frame=2)


def compare(info, resource, seconds, volume, pitch, trim, tail, tempo):
    duration = seconds / pitch + tail - trim
    assert info["resource_save_id"] == resource and info["frame"] == 2, info
    assert info["loop"] == (tail > 0), info
    for key, expected in {
        "source_duration_seconds": seconds, "volume": volume, "pitch": pitch,
        "trim_start_seconds": trim, "tail_adjustment_seconds": tail,
        "duration_seconds": duration, "duration_frames": duration * tempo,
        "end_frame": 2 + duration * tempo,
    }.items():
        assert math.isclose(info[key], expected, rel_tol=0, abs_tol=1e-8), (key, expected, info)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-audio-controls-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="audio-controls", folder=str(root / "project"))
    first_samples = tone(root / "tone-a.wav", 1000, 1000)
    second_samples = tone(root / "tone-b.wav", 4410, 300)
    first = call("import_asset", path=str(root / "tone-a.wav"), type="sound")
    a = ready(first["filename"])
    second = call("import_asset", path=str(root / "tone-b.wav"), type="sound")
    b = ready(second["filename"])
    waveform(a, first_samples, first["filename"])
    waveform(b, second_samples, second["filename"])
    mixed_samples = []
    for i in range(441 * 7 + 17):
        group, j = divmod(i, 441)
        left = (97 * j + 101 * group) % 30001
        right = (79 * j + 59 * group) % 30001
        signs = group % 4
        mixed_samples.append(((-left, -right), (left, right), (0, 0), (left, -right))[signs])
    mixed_samples[440] = (-32768, -1)
    mixed_samples[441] = (1, 32767)
    mixed_samples[2047] = (-32768, 0)
    mixed_samples[2048] = (0, -32767)
    mixed_samples[-1] = (-32768, 32767)
    write_pcm(root / "mixed-peaks.wav", mixed_samples)
    mixed = call("import_asset", path=str(root / "mixed-peaks.wav"), type="sound")
    waveform(ready(mixed["filename"]), mixed_samples, mixed["filename"])
    print("native waveform signed extrema, crossed packet buckets and partial tail verified")
    call("get_audio_waveform", resource_save_id="minecraft", error=True)
    audio = call("create_object", type="audio_track", name="typed-audio")["save_id"]
    other = call("create_object", type="cube", name="unrelated")["save_id"]
    tempo = call("get_app_state")["project_tempo"]
    sa, sb = len(first_samples) / rate, len(second_samples) / rate
    call("add_keyframe", save_id=audio, frame=2, values={
        "sound_obj": a, "sound_volume": 0.6, "sound_pitch": 1.1, "sound_start": 0.001, "sound_end": 0.01,
    })
    compare(inspect(audio), a, sa, 0.6, 1.1, 0.001, 0.01, tempo)
    call("project_action", action="save")
    before = call("get_timeline", save_id=audio)["keyframes"]
    for fields in (
        {"resource_save_id": "minecraft"}, {"pitch": 0.4}, {"volume": 1.1},
        {"trim_start_seconds": -0.1}, {"duration_seconds": 0},
        {"duration_seconds": 0.1, "tail_adjustment_seconds": 0.1},
        {"tail_adjustment_seconds": -1},
    ):
        call("configure_audio_clip", save_id=audio, frame=2, error=True, **fields)
    call("configure_audio_clip", save_id=audio, frame=3, volume=0.4, error=True)
    call("configure_audio_clip", save_id=other, frame=2, volume=0.4, error=True)
    assert call("get_timeline", save_id=audio)["keyframes"] == before
    assert not call("get_app_state")["project_changed"]
    fields = dict(resource_save_id=b, volume=0.4, pitch=1.5, trim_start_seconds=0.005, duration_seconds=0.08)
    tail = 0.08 - sb / 1.5 + 0.005
    result = call("configure_audio_clip", save_id=audio, frame=2, **fields)
    assert result["changed"]
    compare(result, b, sb, 0.4, 1.5, 0.005, tail, tempo)
    assert not call("configure_audio_clip", save_id=audio, frame=2, **fields)["changed"]
    call("select_timelines", save_ids=[other])
    call("history_action", action="undo")
    compare(inspect(audio), a, sa, 0.6, 1.1, 0.001, 0.01, tempo)
    call("history_action", action="redo")
    compare(inspect(audio), b, sb, 0.4, 1.5, 0.005, tail, tempo)
    result = call("configure_audio_clip", save_id=audio, frame=2, tail_adjustment_seconds=-0.02)
    assert result["changed"]
    compare(result, b, sb, 0.4, 1.5, 0.005, -0.02, tempo)
    saved = call("project_action", action="save")["path"]
    assert call("project_action", action="open", path=saved)["loaded"]
    b = ready(second["filename"])
    audio = call("get_timeline", name="typed-audio")["save_id"]
    compare(inspect(audio), b, sb, 0.4, 1.5, 0.005, -0.02, tempo)
    waveform(b, second_samples, second["filename"])
    work = call("create_object", type="audio_track", name="query-audio")["save_id"]
    for frame, duration in ((10, 0.1), (11, 0.15), (20, 0.1)):
        call("add_keyframe", save_id=work, frame=frame, values={"sound_obj": b})
        call("configure_audio_clip", save_id=work, frame=frame, duration_seconds=duration)
    call("set_timeline_flags", save_id=work, hide=True, lock=True)
    call("project_action", action="save")
    state = call("get_app_state")
    all_rows = call("list_audio_clips", save_id=work)["clips"]
    resolved = [r for r in all_rows if r["timing_resolved"]]
    assert [r["frame"] for r in resolved] == [10, 11, 20], all_rows
    for row in resolved:
        assert row["save_id"] == work and row["source_ready"] and row["resource_save_id"] == b, row
        assert row["hidden"] and row["locked"], row
        native = call("configure_audio_clip", save_id=work, frame=row["frame"])
        for field in ("duration_frames", "duration_seconds", "end_frame", "pitch", "volume",
                      "source_duration_seconds", "trim_start_seconds", "tail_adjustment_seconds", "loop"):
            assert row[field] == native[field], (row, native, field)
    first = resolved[0]
    query = dict(save_id=work, start_frame=10, end_frame=first["end_frame"])
    intersection = call("list_audio_clips", **query)["clips"]
    expected = [r for r in resolved if r["frame"] < first["end_frame"] and r["end_frame"] > 10]
    assert intersection == expected, intersection
    page1 = call("list_audio_clips", **query, limit=1)
    assert page1["clips"] == expected[:1], page1
    if len(expected) > 1:
        assert page1["page"]["next_offset"] == 1, page1
        page2 = call("list_audio_clips", **query, limit=1, offset=1)
        assert page2["clips"] == expected[1:2], page2
    boundary = call("list_audio_clips", save_id=work, start_frame=first["end_frame"], end_frame=20)
    assert all(r["frame"] != 10 and r["frame"] != 20 for r in boundary["clips"]), boundary
    full = call("list_audio_clips")["clips"]
    assert {r["save_id"] for r in full if r["timing_resolved"]} == {audio, work}, full
    for args in ({"start_frame": 10}, {"start_frame": 10, "end_frame": 10}, {"limit": 257}, {"save_id": "minecraft"}):
        call("list_audio_clips", error=True, **args)
    after = call("get_app_state")
    for field in ("project_changed", "timeline_marker", "selected_save_ids"):
        assert after[field] == state[field], (field, state, after)
    print("native bounded waveform, one-action audio clip edit history, trims, loop and persistence verified")
    track2 = call("create_object", type="audio_track", name="gain-audio")["save_id"]
    cube = call("create_object", type="cube", name="gain-control")["save_id"]
    for target, frame, gain in ((audio, 4, 0.75), (track2, 5, 0.8), (track2, 7, 0.9)):
        call("add_keyframe", save_id=target, frame=frame, values={
            "sound_obj": b, "sound_volume": gain, "sound_pitch": 1.2,
            "sound_start": 0.015, "sound_end": 0.03,
        })
    targets = [
        {"save_id": audio, "frame": 2, "volume": 0.1},
        {"save_id": audio, "frame": 4, "volume": 0.2},
        {"save_id": track2, "frame": 5, "volume": 0.3},
    ]
    def snapshot():
        result = []
        for target, frame in ((audio, 2), (audio, 4), (track2, 5), (track2, 7)):
            result.append(call("configure_audio_clip", save_id=target, frame=frame))
        return result
    call("select_timelines", save_ids=[cube])
    call("set_playback", marker=5)
    call("project_action", action="save")
    state = call("get_app_state")
    baseline = snapshot()
    call("set_audio_clip_gains", targets=[targets[0], targets[0]], error=True)
    call("set_audio_clip_gains", targets=[targets[0], dict(targets[1], frame=777)], error=True)
    call("set_audio_clip_gains", targets=[targets[0], dict(targets[1], volume=1.1)], error=True)
    assert snapshot() == baseline and not call("get_app_state")["project_changed"]
    result = call("set_audio_clip_gains", targets=targets)
    assert result["changed"] == 3 and result["undo_grouped"], result
    assert [r["volume"] for r in result["targets"]] == [0.1, 0.2, 0.3], result
    changed = snapshot()
    expected = [dict(row, volume=gain) for row, gain in zip(baseline, (0.1, 0.2, 0.3, 0.9))]
    assert changed == expected, (changed, expected)
    assert call("get_app_state")["selected_save_ids"] == state["selected_save_ids"]
    assert call("get_app_state")["timeline_marker"] == state["timeline_marker"]
    assert call("set_audio_clip_gains", targets=targets)["changed"] == 0
    call("select_timelines", save_ids=[track2])
    call("history_action", action="undo")
    assert snapshot() == baseline
    call("history_action", action="redo")
    assert snapshot() == expected
    saved = call("project_action", action="save")["path"]
    assert call("project_action", action="open", path=saved)["loaded"]
    ready(second["filename"])
    audio = call("get_timeline", name="typed-audio")["save_id"]
    track2 = call("get_timeline", name="gain-audio")["save_id"]
    assert snapshot() == expected
    print("native grouped audio gain edit, rejection, selection, undo/redo and persistence verified")
    ranges = [
        {"save_id": audio, "frame": 2, "trim_start_seconds": 0.002, "duration_seconds": 0.09},
        {"save_id": audio, "frame": 4, "tail_adjustment_seconds": -0.01},
        {"save_id": track2, "frame": 5, "trim_start_seconds": 0.009},
        {"save_id": track2, "frame": 7, "trim_start_seconds": 0.015},
    ]
    def meters():
        return [call("get_audio_track_meter", save_id=track, frame=frame, samples=2048)
                for track, frame in ((audio, 2), (audio, 4), (track2, 5), (track2, 7))]
    def all_audio_keys():
        return [[{k: v for k, v in row.items() if k not in ("id", "selected")}
                 for row in call("get_timeline", save_id=track)["keyframes"]]
                for track in (audio, track2)]
    def audio_key_ids():
        return [[(row["frame"], row["id"]) for row in call("get_timeline", save_id=track)["keyframes"]]
                for track in (audio, track2)]
    def assert_audio_state(label, clips, meter, keys):
        got_clips = snapshot()
        assert got_clips == clips, (label, "clips", got_clips, clips)
        got_meter = meters()
        assert got_meter == meter, (label, "meters", got_meter, meter)
        got_keys = all_audio_keys()
        assert got_keys == keys, (label, "authored keys", got_keys, keys)
    baseline_path = Path(call("project_action", action="save")["path"])
    baseline_bytes = baseline_path.read_bytes()
    assert call("project_action", action="open", path=str(baseline_path))["loaded"]
    ready(second["filename"])
    audio = call("get_timeline", name="typed-audio")["save_id"]
    track2 = call("get_timeline", name="gain-audio")["save_id"]
    initial = snapshot()
    initial_meter = meters()
    initial_keys = all_audio_keys()
    for item in ranges:
        call("configure_audio_clip", **item)
    serial = snapshot()
    serial_meter = meters()
    serial_keys = all_audio_keys()
    assert serial[:3] != initial[:3] and all(a != b for a, b in zip(serial[:3], initial[:3]))
    assert serial[3] == initial[3] and serial_meter != initial_meter
    assert Path(call("project_action", action="save")["path"]) == baseline_path
    assert call("project_action", action="open", path=str(baseline_path))["loaded"]
    ready(second["filename"])
    audio = call("get_timeline", name="typed-audio")["save_id"]
    track2 = call("get_timeline", name="gain-audio")["save_id"]
    serial_reopened = snapshot()
    serial_reopened_meter = meters()
    serial_reopened_keys = all_audio_keys()
    assert serial[0]["tail_adjustment_seconds"] != serial_reopened[0]["tail_adjustment_seconds"]
    assert serial_reopened[0]["tail_adjustment_seconds"] == 0.02533
    baseline_path.write_bytes(baseline_bytes)
    assert call("project_action", action="open", path=str(baseline_path))["loaded"]
    ready(second["filename"])
    audio = call("get_timeline", name="typed-audio")["save_id"]
    track2 = call("get_timeline", name="gain-audio")["save_id"]
    cube = call("get_timeline", name="gain-control")["save_id"]
    assert_audio_state("restored baseline", initial, initial_meter, initial_keys)
    batch_key_ids = audio_key_ids()
    call("select_timelines", save_ids=[cube])
    call("set_playback", marker=5)
    call("project_action", action="save")
    state = call("get_app_state")
    for bad in (
        ranges[:1] + [ranges[0]],
        ranges[:1] + [dict(ranges[1], frame=777)],
        ranges[:1] + [dict(ranges[1], tail_adjustment_seconds=-100)],
        ranges[:1] + [dict(ranges[1], duration_seconds=0.1)],
        ranges[:1] + [dict(ranges[1], trim_start_seconds=-0.1)],
        ranges[:1] + [dict(ranges[1], trim_start_seconds="0.01")],
        ranges[:1] + [{"save_id": work, "frame": 10, "duration_seconds": 0.05}],
        ranges[:1] + [{"save_id": cube, "frame": 0, "duration_seconds": 0.05}],
    ):
        call("set_audio_clip_ranges", targets=bad, error=True)
        assert_audio_state("rejected range", initial, initial_meter, initial_keys)
        assert audio_key_ids() == batch_key_ids
        assert not call("get_app_state")["project_changed"]
    result = call("set_audio_clip_ranges", targets=ranges)
    assert result["changed"] == 3 and result["undo_grouped"], result
    assert [row["changed"] for row in result["targets"]] == [True, True, True, False]
    for actual, reference in zip(result["targets"], serial):
        for field in ("save_id", "frame", "trim_start_seconds", "tail_adjustment_seconds",
                      "duration_frames", "duration_seconds", "end_frame"):
            assert actual[field] == reference[field], (field, actual, reference)
    observed = snapshot()
    assert observed == serial, ("clip state", [(i, {k: (a.get(k), b.get(k)) for k in a.keys() | b.keys() if a.get(k) != b.get(k)}) for i, (a, b) in enumerate(zip(observed, serial))])
    observed_meter = meters()
    assert observed_meter == serial_meter, ("clip meter", [(i, {k: (a.get(k), b.get(k)) for k in a.keys() | b.keys() if a.get(k) != b.get(k)}) for i, (a, b) in enumerate(zip(observed_meter, serial_meter))])
    assert all_audio_keys() == serial_keys, ("grouped authored keys", all_audio_keys(), serial_keys)
    assert audio_key_ids() == batch_key_ids
    for field in ("timeline_marker", "selected_save_ids"):
        assert call("get_app_state")[field] == state[field]
    assert call("set_audio_clip_ranges", targets=ranges)["changed"] == 0
    call("select_timelines", save_ids=[track2])
    call("history_action", action="undo")
    assert_audio_state("grouped undo", initial, initial_meter, initial_keys)
    assert audio_key_ids() == batch_key_ids
    call("history_action", action="redo")
    assert all_audio_keys() == serial_keys, ("redo authored keys", all_audio_keys(), serial_keys)
    assert audio_key_ids() == batch_key_ids
    observed = snapshot()
    assert observed == serial, ("clip state", [(i, {k: (a.get(k), b.get(k)) for k in a.keys() | b.keys() if a.get(k) != b.get(k)}) for i, (a, b) in enumerate(zip(observed, serial))])
    observed_meter = meters()
    assert observed_meter == serial_meter, ("clip meter", [(i, {k: (a.get(k), b.get(k)) for k in a.keys() | b.keys() if a.get(k) != b.get(k)}) for i, (a, b) in enumerate(zip(observed_meter, serial_meter))])
    saved = call("project_action", action="save")["path"]
    assert call("project_action", action="open", path=saved)["loaded"]
    ready(second["filename"])
    audio = call("get_timeline", name="typed-audio")["save_id"]
    track2 = call("get_timeline", name="gain-audio")["save_id"]
    observed = snapshot()
    assert observed == serial_reopened, ("persisted clip state", observed, serial_reopened)
    observed_meter = meters()
    assert observed_meter == serial_reopened_meter, ("persisted clip meter", observed_meter, serial_reopened_meter)
    assert all_audio_keys() == serial_reopened_keys, ("reopened authored keys", all_audio_keys(), serial_reopened_keys)
    print("native grouped audio clip ranges match serial native edits, exact meters, one-action history and persistence")
    move_a = call("create_object", type="audio_track", name="move-a")["save_id"]
    move_b = call("create_object", type="audio_track", name="move-b")["save_id"]
    source = ready(second["filename"])
    for track, frame, gain, pitch, start, tail in (
        (move_a, 20, 0.25, 1.0, 0.01, 0.02),
        (move_a, 40, 0.7, 1.25, 0.003, -0.01),
        (move_a, 56, 0.5, 1.0, 0.0, 0.0),
        (move_b, 64, 0.6, 0.75, 0.005, 0.01),
        (move_b, 88, 0.2, 1.0, 0.002, 0.0),
    ):
        call("add_keyframe", save_id=track, frame=frame, values={
            "sound_obj": source, "sound_volume": gain, "sound_pitch": pitch,
            "sound_start": start, "sound_end": tail,
        })
    moves = [
        {"save_id": move_a, "frame": 40, "new_frame": 20},
        {"save_id": move_b, "frame": 64, "new_frame": 80},
        {"save_id": move_a, "frame": 20, "new_frame": 40},
        {"save_id": move_b, "frame": 88, "new_frame": 88},
    ]
    def movement_keys(runtime=True):
        return [[{k: v for k, v in row.items() if k != "selected" and (runtime or k != "id")}
                 for row in call("get_timeline", save_id=track)["keyframes"]]
                for track in (move_a, move_b)]
    def clip_at(track, frame):
        return call("configure_audio_clip", save_id=track, frame=frame)
    def meter_at(track, frame):
        value = call("get_audio_track_meter", save_id=track, frame=frame, samples=1024)
        return {k: v for k, v in value.items() if k not in ("frame", "first_sample")}
    old_points = [(move_a, 20), (move_a, 40), (move_b, 64), (move_b, 88)]
    new_points = [(move_a, 40), (move_a, 20), (move_b, 80), (move_b, 88)]
    saved = call("project_action", action="save")["path"]
    assert call("project_action", action="open", path=saved)["loaded"]
    ready(second["filename"])
    call("select_timelines", save_ids=[call("get_timeline", name="gain-control")["save_id"]])
    call("set_playback", marker=5)
    call("project_action", action="save")
    state = call("get_app_state")
    move_baseline = movement_keys()
    original_clips = [clip_at(track, frame) for track, frame in old_points]
    original_meters = [meter_at(track, frame) for track, frame in old_points]
    assert all(value["active_clips"] == 1 and max(value["peak"]) > 0 for value in original_meters)
    for bad in (
        [moves[0], moves[0]],
        [moves[0], dict(moves[2], new_frame=56)],
        [dict(moves[0], new_frame=44), dict(moves[2], new_frame=44)],
        [dict(moves[0], new_frame=-1)],
        [dict(moves[0], new_frame=1.5)],
        [dict(moves[0], frame=777)],
        [{"save_id": work, "frame": 10, "new_frame": 12}],
    ):
        call("move_audio_clips", targets=bad, error=True)
        assert movement_keys() == move_baseline
        assert not call("get_app_state")["project_changed"]
    move_result = call("move_audio_clips", targets=moves)
    assert move_result == {"changed": 3, "undo_grouped": True, "targets": [
        dict(item, changed=item["frame"] != item["new_frame"]) for item in moves]}, move_result
    expected_keys = []
    for track, keys in zip((move_a, move_b), move_baseline):
        frame_map = {item["frame"]: item["new_frame"] for item in moves if item["save_id"] == track}
        expected_keys.append(sorted((dict(row, frame=frame_map.get(row["frame"], row["frame"])) for row in keys),
                                    key=lambda row: row["frame"]))
    assert movement_keys() == expected_keys, ("native move keys", movement_keys(), expected_keys)
    for old, (track, new_frame), expected_meter in zip(original_clips, new_points, original_meters):
        new = clip_at(track, new_frame)
        assert new == dict(old, frame=new_frame, end_frame=new_frame + old["duration_frames"]), (old, new)
        assert meter_at(track, new_frame) == expected_meter
    for field in ("timeline_marker", "selected_save_ids"):
        assert call("get_app_state")[field] == state[field]
    assert call("move_audio_clips", targets=[{"save_id": move_b, "frame": 80, "new_frame": 80}])["changed"] == 0
    call("select_timelines", save_ids=[move_b])
    call("history_action", action="undo")
    assert movement_keys() == move_baseline and [meter_at(*point) for point in old_points] == original_meters
    call("history_action", action="redo")
    assert movement_keys() == expected_keys and [meter_at(*point) for point in new_points] == original_meters
    saved = call("project_action", action="save")["path"]
    assert call("project_action", action="open", path=saved)["loaded"]
    ready(second["filename"])
    assert movement_keys(False) == [[{k: v for k, v in row.items() if k != "id"} for row in keys] for keys in expected_keys]
    assert [meter_at(*point) for point in new_points] == original_meters
    print("native audio clip moves preserve exact authored keys, clip timing, translated meters, one-action undo/redo and persistence")


    print("native audio clip interval query, pagination, metadata and read-only scene state verified")
