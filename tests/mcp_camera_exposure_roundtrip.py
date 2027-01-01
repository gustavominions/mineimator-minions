import argparse
import json
import hashlib
import math
from pathlib import Path
import tempfile
import urllib.request

parser = argparse.ArgumentParser(description="native camera exposure roundtrip regression")
parser.add_argument("--disposable-editor", required=True, type=int)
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
    call("set_timeline_values", save_id=control_effect, frame=0, values={"CAM_FX_EXPOSURE":1.5})
    call("select_timelines", save_ids=[control_cube])
    call("set_playback", marker=5, playing=False)

    def exposure(frame):
        return call("get_camera_exposure", camera_save_id=roundtrip_camera, frame=frame)

    def exposure_snapshot():
        return {sid:[{key:value for key,value in row.items() if key!="selected"}
                     for row in call("get_timeline", save_id=sid)["keyframes"]]
                for sid in (roundtrip_camera,control_camera,roundtrip_effect,control_effect,control_cube)}

    def multipliers():
        return [exposure(frame)["multiplier"] for frame in (0,10)]

    before=exposure_snapshot()
    print("native exposure authored before",multipliers(),flush=True)
    assert multipliers()==raw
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
    stored=next(row for row in disk["timelines"] if row["id"]==roundtrip_effect)["keyframes"]
    assert [stored[str(frame)]["CAM_FX_EXPOSURE"] for frame in (0,10)]==quantized
    reads=[exposure(frame) for frame in (0,10)]
    targets=[{"camera_save_id":roundtrip_camera,"frame":row["frame"],"stops":row["stops"]} for row in reads]
    result=call("set_camera_exposure_keys", targets=targets)
    print("native exposure baseline raw multipliers",raw,"round-trip authored",multipliers(),flush=True)
    assert result["undo_grouped"] and result["changed"]==2
    assert [row["requested_stops"] for row in result["targets"]]==[row["stops"] for row in reads]
    assert [row["multiplier"] for row in result["targets"]]==multipliers()==quantized
    assert all(row["changed"] for row in result["targets"])
    after=exposure_snapshot()
    expected={sid:[dict(row,values=dict(row["values"])) for row in rows] for sid,rows in before.items()}
    for frame,value in zip((0,10),quantized):
        row=next(row for row in expected[roundtrip_effect] if row["frame"]==frame)
        row["values"]["CAM_FX_EXPOSURE"]=value
    assert after==expected
    changed=call("get_app_state")
    assert changed["project_changed"] and changed["timeline_marker"]==state["timeline_marker"] and changed["selected_save_ids"]==state["selected_save_ids"]
    assert path.read_bytes()==source
    call("history_action", action="undo")
    assert exposure_snapshot()==before and multipliers()==raw
    call("history_action", action="redo")
    assert exposure_snapshot()==after and multipliers()==quantized
    call("history_action", action="undo")
    assert exposure_snapshot()==before and multipliers()==raw
    assert path.read_bytes()==source
    call("set_playback", marker=state["timeline_marker"], playing=False)
    call("select_timelines", save_ids=[control_cube])
    assert multipliers()==raw and exposure_snapshot()==before
    resaved=call("project_action", action="save")
    restored=path.read_bytes()
    print("native exposure restored source",hashlib.sha256(source).hexdigest(),
          hashlib.sha256(restored).hexdigest(),flush=True)
    assert resaved["saved"] and restored==source
    assert not call("get_app_state")["project_changed"] and multipliers()==raw
    assert call("project_action", action="open", path=str(path))["loaded"]
    assert multipliers()==quantized and not call("get_app_state")["project_changed"]
    assert path.read_bytes()==source
    print("native exposure roundtrip baseline mutates live authored precision and history while existing five-decimal source serialization is unchanged",flush=True)
