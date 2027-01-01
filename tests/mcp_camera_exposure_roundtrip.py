import argparse
import copy
import json
import hashlib
import math
from pathlib import Path
import tempfile
import urllib.request
from mcp_save_diagnostics import report_save_failure as report_failure

parser = argparse.ArgumentParser(description="native camera exposure roundtrip regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--save-failure-root", type=Path)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if raw or error else json.loads(result["content"][0]["text"])


def report_save_failure(result, before, after, read_error=None):
    report_failure(result, before, after, read_error, evidence_root=opts.save_failure_root,
                   prefix="exposure-save-failure-", label="native exposure save failure")


def assert_exact_save(path, expected):
    save_result = call("project_action", action="save")
    resaved = None
    try:
        if save_result["saved"]:
            resaved = path.read_bytes()
    except OSError as exc:
        report_save_failure(save_result, expected, None, repr(exc))
        raise
    if not save_result["saved"] or resaved != expected:
        read_error = None
        if not save_result["saved"]:
            try:
                resaved = path.read_bytes()
            except OSError as exc:
                read_error = repr(exc)
        report_save_failure(save_result, expected, resaved, read_error)
    assert save_result["saved"] and resaved == expected


with tempfile.TemporaryDirectory(prefix="minions-exposure-roundtrip-") as folder:
    call("project_action", action="new", name="exposure-roundtrip", folder=folder)
    roundtrip_camera=call("create_object", type="camera", name="precision camera")["save_id"]
    control_camera=call("create_object", type="camera", name="control camera")["save_id"]
    control_cube=call("create_object", type="cube", name="control selection")["save_id"]
    roundtrip_effect=call("add_camera_effect", camera_save_id=roundtrip_camera, effect="light_management")["effect_save_id"]
    control_effect=call("add_camera_effect", camera_save_id=control_camera, effect="light_management")["effect_save_id"]
    raw=[1/256, 1/3]
    quantized=[0.00391, 0.33333]
    for frame,value in zip((0,10),raw):
        call("set_timeline_values", save_id=roundtrip_effect, frame=frame,
             values={"CAM_FX_EXPOSURE":value,"TRANSITION":"linear"})
    call("set_timeline_values", save_id=control_effect, frame=0, values={"CAM_FX_EXPOSURE":1})

    def exposure(frame):
        return call("get_camera_exposure", camera_save_id=roundtrip_camera, frame=frame)

    def exposure_snapshot():
        return {sid:[{key:value for key,value in row.items() if key!="selected"}
                     for row in call("get_timeline", save_id=sid)["keyframes"]]
                for sid in (roundtrip_camera,control_camera,roundtrip_effect,control_effect,control_cube)}

    def multipliers():
        return [exposure(frame)["multiplier"] for frame in (0,10)]

    before_sentinel=exposure_snapshot()
    call("set_timeline_values", save_id=control_effect, frame=0, values={"CAM_FX_EXPOSURE":1.5})
    call("select_timelines", save_ids=[control_cube])
    call("set_playback", marker=5, playing=False)

    before=exposure_snapshot()
    assert before!=before_sentinel and multipliers()==raw
    assert exposure(0)["stops"]==-8
    assert abs(exposure(10)["stops"]-math.log2(raw[1]))<1e-12
    saved=call("project_action", action="save")
    path=Path(saved["path"])
    assert saved["saved"] and path.is_file()
    source=path.read_bytes()
    state=call("get_app_state")
    assert not state["project_changed"] and state["timeline_marker"]==5 and state["selected_save_ids"]==[control_cube]
    assert exposure_snapshot()==before and multipliers()==raw
    disk=json.loads(source)

    def disk_values(document):
        return next(row for row in document["timelines"] if row["id"]==roundtrip_effect)["keyframes"]

    assert [disk_values(disk)[str(frame)]["CAM_FX_EXPOSURE"] for frame in (0,10)]==quantized

    def targets_for_current_values():
        return [{"camera_save_id":roundtrip_camera,"frame":row["frame"],"stops":row["stops"]}
                for row in (exposure(0),exposure(10))]

    def assert_noop(snapshot, values):
        reads=[exposure(frame) for frame in (0,10)]
        app=call("get_app_state")
        result=call("set_camera_exposure_keys", targets=targets_for_current_values())
        assert result["undo_grouped"] and result["changed"]==0, result
        assert [row["requested_stops"] for row in result["targets"]]==[row["stops"] for row in reads]
        assert [row["multiplier"] for row in result["targets"]]==multipliers()==values
        assert all(not row["changed"] for row in result["targets"])
        for row,read in zip(result["targets"],reads):
            assert {key:value for key,value in row.items() if key not in ("requested_stops","changed")}==read
        assert exposure_snapshot()==snapshot and call("get_app_state")==app
        assert path.read_bytes()==source

    assert_noop(before,raw)
    print("native exposure exact no-op preserves",multipliers(),flush=True)
    call("history_action", action="undo")
    assert exposure_snapshot()==before_sentinel and multipliers()==raw
    call("history_action", action="redo")
    assert exposure_snapshot()==before and multipliers()==raw
    call("set_playback", marker=state["timeline_marker"], playing=False)
    call("select_timelines", save_ids=[control_cube])
    assert_exact_save(path, source)
    clean=call("get_app_state")
    assert not clean["project_changed"] and clean["timeline_marker"]==5 and clean["selected_save_ids"]==[control_cube]

    targets=targets_for_current_values()
    targets[1]["stops"]=0.5
    mixed=[raw[0],round(math.sqrt(2),5)]
    result=call("set_camera_exposure_keys", targets=targets)
    assert result["undo_grouped"] and result["changed"]==1, result
    assert [row["requested_stops"] for row in result["targets"]]==[row["stops"] for row in targets]
    assert [row["changed"] for row in result["targets"]]==[False,True]
    assert [row["multiplier"] for row in result["targets"]]==multipliers()==mixed
    assert all({key:value for key,value in row.items() if key not in ("requested_stops","changed")}==exposure(row["frame"])
               for row in result["targets"])
    after=exposure_snapshot()
    expected=copy.deepcopy(before)
    row=next(row for row in expected[roundtrip_effect] if row["frame"]==10)
    row["values"]["CAM_FX_EXPOSURE"]=mixed[1]
    assert after==expected
    changed=call("get_app_state")
    assert changed["project_changed"] and changed["timeline_marker"]==clean["timeline_marker"] and changed["selected_save_ids"]==clean["selected_save_ids"]
    assert path.read_bytes()==source
    assert_noop(after,mixed)
    call("history_action", action="undo")
    assert exposure_snapshot()==before and multipliers()==raw
    assert path.read_bytes()==source
    call("history_action", action="redo")
    assert exposure_snapshot()==after and multipliers()==mixed
    assert path.read_bytes()==source
    call("history_action", action="undo")
    assert exposure_snapshot()==before and multipliers()==raw
    call("set_playback", marker=state["timeline_marker"], playing=False)
    call("select_timelines", save_ids=[control_cube])
    assert multipliers()==raw and exposure_snapshot()==before
    resaved=call("project_action", action="save")
    try:
        restored=path.read_bytes()
    except OSError as exc:
        report_save_failure(resaved,source,None,repr(exc))
        raise
    print("native exposure restored source",hashlib.sha256(source).hexdigest(),
          hashlib.sha256(restored).hexdigest(),flush=True)
    if not resaved["saved"] or restored!=source:
        report_save_failure(resaved,source,restored)
    assert resaved["saved"] and restored==source
    assert not call("get_app_state")["project_changed"] and multipliers()==raw
    call("history_action", action="redo")
    assert exposure_snapshot()==after and multipliers()==mixed
    call("set_playback", marker=state["timeline_marker"], playing=False)
    call("select_timelines", save_ids=[control_cube])
    assert path.read_bytes()==source
    assert call("project_action", action="save")["saved"]
    committed=path.read_bytes()
    expected_disk=copy.deepcopy(disk)
    disk_values(expected_disk)["10"]["CAM_FX_EXPOSURE"]=mixed[1]
    assert json.loads(committed)==expected_disk
    assert committed!=source and not call("get_app_state")["project_changed"]
    assert multipliers()==mixed
    assert call("project_action", action="open", path=str(path))["loaded"]
    assert multipliers()==[quantized[0],mixed[1]] and not call("get_app_state")["project_changed"]
    assert path.read_bytes()==committed
    call("set_playback", marker=state["timeline_marker"], playing=False)
    call("select_timelines", save_ids=[control_cube])
    assert_exact_save(path, committed)
    print("native exposure exact no-op preserves raw authored values and history; mixed edit and canonical project roundtrip passed",flush=True)
