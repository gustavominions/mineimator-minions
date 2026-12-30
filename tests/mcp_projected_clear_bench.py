import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import statistics
import struct
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--mode", required=True, choices=("clear","reuse"))
parser.add_argument("--output", required=True, type=Path)
parser.add_argument("--groups", type=int, default=3)
opts = parser.parse_args()
assert 2 <= opts.groups <= 8
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def exchange(request):
    body = json.dumps(request).encode()
    req = urllib.request.Request(url,body,headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        return json.load(response)

def request(name,args):
    global rid
    rid += 1
    return {"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}}

def call(name, /, **args):
    req = request(name,args)
    reply = exchange(req)
    assert reply["id"] == req["id"] and "error" not in reply, reply
    assert not reply["result"].get("isError",False), (name,reply)
    return json.loads(reply["result"]["content"][0]["text"])

def ready():
    deadline = time.monotonic()+180
    while time.monotonic() < deadline:
        state = call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError(("native idle",state))

def aim(sid):
    values = call("get_timeline",save_id=sid)["values"]
    authored = {axis:round(values.get(axis,0)) for axis in ("ROT_X","ROT_Z")}
    call("set_timeline_values",save_id=sid,values=authored)

def measure(camera,phase,renderer,expected):
    state = ready()
    assert state["timeline_marker"] == 0 and not state["timeline_playing"]
    assert state["render_queue"]["state"] == "idle" and not state["render_queue"]["jobs"]
    groups = []
    args = {"camera_save_id":camera,"renderer":renderer,"width":960,"height":540,
            "samples":2,"frame":0,"profile":True}
    for group in range(opts.groups+1):
        assert call("get_app_state") == state
        requests = [request("render_camera_frame",args) for _ in range(2)]
        start = time.perf_counter()
        reply = exchange(requests)
        wall_ms = (time.perf_counter()-start)*1000
        by_id = {item["id"]:item for item in reply}
        assert set(by_id) == {req["id"] for req in requests} and len(by_id) == len(reply)
        rows = []
        for req in requests:
            item = by_id[req["id"]]
            assert "error" not in item and not item["result"].get("isError",False), item
            result = item["result"]
            meta = json.loads(result["content"][0]["text"])
            image = base64.b64decode(result["content"][1]["data"],validate=True)
            assert image[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II",image[16:24]) == (960,540)
            digest = hashlib.sha256(image).hexdigest()
            if expected:
                assert expected == digest, (phase,renderer,expected,digest)
            else:
                expected = digest
            clear = meta["projected_clear"]
            assert set(clear) == {"requests","shadowless","safe","reusable","skipped","requested_color_bytes","color_fill_bytes","cpu_ms"}, clear
            assert clear["requests"] >= clear["shadowless"] >= clear["safe"] >= clear["reusable"] >= clear["skipped"] >= 0, clear
            assert clear["color_fill_bytes"] <= clear["requested_color_bytes"], clear
            assert clear["requests"] > 0 and clear["shadowless"] > 0 and clear["cpu_ms"] >= 0
            if opts.mode == "clear":
                assert clear["skipped"] == 0 and clear["color_fill_bytes"] == clear["requested_color_bytes"], clear
            else:
                assert clear["skipped"] == clear["reusable"], clear
            rows.append({"png_sha256":digest,"projected_clear":clear,"render_ms":meta["timing_ms"]["render"],
                         "preview_ms":meta["timing_ms"]["total"],"shadows_ms":meta["render_pass_ms"]["shadows"]})
        assert call("get_app_state") == state
        if group:
            groups.append({"wall_ms":wall_ms,"renders":rows})
            print("PROJECTED_CLEAR_GROUP",phase,renderer,group,
                  sum(row["projected_clear"]["reusable"] for row in rows),
                  sum(row["projected_clear"]["skipped"] for row in rows),
                  sum(row["projected_clear"]["color_fill_bytes"] for row in rows),
                  sum(row["shadows_ms"] for row in rows),flush=True)
    return {"groups":groups,"png_sha256":expected}

ready()
with tempfile.TemporaryDirectory(prefix="minions-projected-clear-") as tmp:
    root = Path(tmp)
    call("project_action",action="new",name="projected clear benchmark",folder=str(root))
    camera = call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-230,100],target=[0,0,12])
    aim(camera)
    call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#202020",
         ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45,twilight=False,brightness=1)
    call("create_object",type="cube",name="floor",values={"POS_Z":-6,"SCA_X":12,"SCA_Y":12,"SCA_Z":.5,
                "RGB_MUL":"#808080"})
    for i in range(8):
        call("create_object",type="cube",name=f"cube {i}",values={"POS_X":(i%4-1.5)*25,
                    "POS_Y":(i//4-.5)*30,"POS_Z":8,"RGB_MUL":"#A0A0A0"})
    projected = []
    for i in range(12):
        kind = "spot_light" if i % 2 == 0 else "area_light"
        v = {"POS_X":(i%4-1.5)*14,"POS_Y":-60-(i//4)*15,"POS_Z":75,
             "LIGHT_RANGE":250,"LIGHT_STRENGTH":.15,"LIGHT_COLOR":("#FFDFC0" if i%3==0 else "#C0DFFF")}
        if kind == "spot_light":
            v["LIGHT_SPOT_RADIUS"] = 100
        else:
            v["LIGHT_AREA_SIZE_X"] = 140
            v["LIGHT_AREA_SIZE_Z"] = 140
        sid = call("create_object",type=kind,name=f"projected {i}",values=v,look_at=[0,0,8])["save_id"]
        aim(sid)
        projected.append(sid)
        if i == 7:
            point = call("create_object",type="point_light",name="intervening point",
                         values={"POS_X":0,"POS_Y":-35,"POS_Z":50,"LIGHT_RANGE":150,"LIGHT_STRENGTH":.1,
                                 "LIGHT_COLOR":"#FFFFFF"})["save_id"]
    call("set_playback",marker=0,playing=False)
    saved = call("project_action",action="save")
    assert saved["saved"]
    path = Path(saved["path"])
    original = json.loads(path.read_bytes())
    timeline_ids = [t["id"] for t in original["timelines"]]
    assert [timeline_ids.index(sid) for sid in projected] == sorted(timeline_ids.index(sid) for sid in projected)
    assert timeline_ids.index(projected[7]) < timeline_ids.index(point) < timeline_ids.index(projected[8])
    results = {}
    for phase in ("shadowless","mixed"):
        authored = copy.deepcopy(original)
        expected_flags = {sid:phase=="mixed" and i in (3,7) for i,sid in enumerate(projected)}
        expected_flags[point] = True
        for t in authored["timelines"]:
            if t["id"] in expected_flags:
                t["shadows"] = expected_flags[t["id"]]
                if t["id"] == point:
                    t["hide"] = phase=="shadowless"
        path.write_text(json.dumps(authored,separators=(",",":")),encoding="utf-8")
        assert call("project_action",action="open",path=str(path))["loaded"]
        ready()
        call("set_playback",marker=0,playing=False)
        assert call("project_action",action="save")["saved"]
        roundtrip = json.loads(path.read_bytes())
        assert {t["id"]:t["shadows"] for t in roundtrip["timelines"] if t["id"] in expected_flags} == expected_flags
        assert next(t["hide"] for t in roundtrip["timelines"] if t["id"]==point) == (phase=="shadowless")
        results[phase] = {}
        for renderer in ("standard","realistic"):
            results[phase][renderer] = measure(camera,phase,renderer,None)
    assert all(results["shadowless"][r]["png_sha256"] != results["mixed"][r]["png_sha256"]
               for r in ("standard","realistic"))
    opts.output.write_text(json.dumps({"mode":opts.mode,"groups":opts.groups,"results":results},sort_keys=True),encoding="utf-8")

print("native projected clear: actual 960x540 shadowless/mixed light PNG parity, full native render and clear counters")
