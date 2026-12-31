import argparse
import base64
import copy
import hashlib
import http.client
import json
from pathlib import Path
import re
import struct
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--editor-pid", required=True, type=int)
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--control", required=True, type=Path)
parser.add_argument("--fixture-root", required=True, type=Path)
parser.add_argument("--phase", required=True, choices=("fractional","duplicate-a","duplicate-b","adaptive-alias"))
args = parser.parse_args()
root = args.fixture_root.resolve()
root.mkdir(parents=True, exist_ok=True)
url = f"http://127.0.0.1:{args.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(tool, *, image=False, **fields):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":tool,"arguments":fields}}).encode(),
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=120) as response:
        reply=json.load(response)
    assert "error" not in reply, reply
    result=reply["result"]
    assert not result.get("isError"), (tool, fields, result)
    if image:
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II",png[16:24])==(192,128)
        return hashlib.sha256(png).hexdigest()
    return json.loads(result["content"][0]["text"])


def ready(path=None):
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and not state["window_state"] and (
            path is None or Path(state["project_file"]).resolve()==path.resolve()):
            return
        time.sleep(.1)
    raise AssertionError("editor not ready")


def open_contract(path, mode, orphan_count):
    args.control.write_text(mode,encoding="ascii")
    offset=args.trace.stat().st_size
    assert call("project_action",action="open",path=str(path))["loaded"]
    ready(path)
    text=args.trace.read_bytes()[offset:].decode(errors="replace")
    owners=re.findall(r"^SPARSE_CONTRACT_OWNER ([AB]) total=(\d+) owned=(\d+) orphaned=(\d+)$",text,re.M)
    assert len(owners)==1, text
    actual,total,owned,orphaned=owners[0]
    assert actual==mode and int(total)==int(owned)+int(orphaned) and int(orphaned)==orphan_count, owners
    rows=[line for line in text.splitlines() if line.startswith("SPARSE_ORDER ")]
    assert len(rows)==1 and rows[0].split()[1]==mode, rows
    fields={k:int(v) for k,v in (field.split("=") for field in rows[0].split()[2:])}
    print("native contract open", mode, orphaned, rows[0],flush=True)
    return fields


def snapshot(path, name, manifest, expected_positions):
    out=root/(name+".miproject")
    assert call("project_action",action="save",path=str(out))["saved"]
    data=out.read_bytes()
    saved=json.loads(data)
    timelines={entry["id"]:entry for entry in saved["timelines"]}
    keyframes=timelines[manifest["cube"]]["keyframes"]
    assert [float(k) for k in keyframes]==expected_positions, keyframes
    png=call("render_camera_frame",image=True,camera_save_id=manifest["camera"],renderer="standard",
             frame=4,width=192,height=128,samples=1)
    return data,png,keyframes


def process_exited():
    status=Path(f"/proc/{args.editor_pid}/stat")
    if not status.exists():
        return True
    return status.read_text().rsplit(")",1)[1].split()[0]=="Z"


ready()
if args.phase=="adaptive-alias":
    call("project_action",action="new",name="adaptive-alias-seed",folder=str(root))
    call("set_playback",tempo=30,marker=0,playing=False)
    cube=call("create_object",type="cube",name="contract cube")["save_id"]
    camera=call("create_object",type="camera",name="contract camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[-100,-70,50],target=[0,0,0])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    for frame,x in ((0,0),(1,10),(10,20)):
        call("set_timeline_values",save_id=cube,frame=frame,values={"POS_X":x,"TRANSITION":"linear"})
    seed=json.loads(Path(call("project_action",action="save")["path"]).read_bytes())
    seed["project"]["name"]="adaptive alias"
    item=next(row for row in seed["timelines"] if row["id"]==cube)
    keys=item["keyframes"]
    assert set(keys)=={"0","1","10"},keys
    keys["25000"]=keys.pop("10")
    keys["01"]=dict(keys["1"],POS_X=33)
    path=root/"adaptive-alias.miproject"
    original=json.dumps(seed,separators=(",",":")).encode()
    path.write_bytes(original)
    native=open_contract(path,"B",1)
    assert native["sparse_tracks"]==0 and native["sparse_entries"]==0 and native["dense_slots"]>=25001,native
    saved,png,keys=snapshot(path,"adaptive-alias-first",{"cube":cube,"camera":camera},[0,1,25000])
    assert keys["1"]["POS_X"] in (10,33),keys
    assert path.read_bytes()==original
    print("native adaptive alias first-open falls back to dense with existing duplicate classification",
          {"winner":keys["1"]["POS_X"],"saved_sha256":hashlib.sha256(saved).hexdigest(),"png":png},flush=True)
    raise SystemExit(0)
if args.phase=="fractional":
    call("project_action",action="new",name="contract-seed",folder=str(root))
    call("set_playback",tempo=30,marker=0,playing=False)
    cube=call("create_object",type="cube",name="contract cube")["save_id"]
    camera=call("create_object",type="camera",name="contract camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[-100,-70,50],target=[0,0,0])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    call("set_timeline_values",save_id=cube,frame=0,values={"POS_X":0,"TRANSITION":"linear"})
    call("set_timeline_values",save_id=cube,frame=1,values={"POS_X":10,"TRANSITION":"linear"})
    call("set_timeline_values",save_id=cube,frame=10,values={"POS_X":20,"TRANSITION":"linear"})
    seed=json.loads(Path(call("project_action",action="save")["path"]).read_bytes())
    for label in ("fractional","duplicate"):
        doc=copy.deepcopy(seed)
        doc["project"]["name"]=label
        item=next(row for row in doc["timelines"] if row["id"]==cube)
        keys=item["keyframes"]
        assert set(keys)=={"0","1","10"},keys
        if label=="fractional":
            keys["1.5"]=keys.pop("1")
        else:
            keys["01"]=dict(keys["1"],POS_X=33)
        (root/(label+".miproject")).write_bytes(json.dumps(doc,separators=(",",":")).encode())
    manifest={"cube":cube,"camera":camera}
    (root/"manifest.json").write_text(json.dumps(manifest),encoding="utf-8")
    path=root/"fractional.miproject"
    original=path.read_bytes()
    expected=None
    for i,mode in enumerate("ABBA"):
        native=open_contract(path,mode,0)
        assert native["dense_tracks"]>=1
        if mode=="B":
            assert native["sparse_tracks"]>=1
        result=snapshot(path,"frac-"+str(i),manifest,[0,1.5,10])
        if expected is None:
            expected=result
        assert result==expected and path.read_bytes()==original
    print("native fractional-only fallback survives exact A/B save and render",flush=True)
else:
    manifest=json.loads((root/"manifest.json").read_text())
    path=root/"duplicate.miproject"
    original=path.read_bytes()
    mode="A" if args.phase=="duplicate-a" else "B"
    open_contract(path,mode,1)
    saved,png,keys=snapshot(path,args.phase,manifest,[0,1,10])
    assert keys["1"]["POS_X"] in (10,33), keys
    result={"sha256":hashlib.sha256(saved).hexdigest(),"png":png,"winner":keys["1"]["POS_X"]}
    assert path.read_bytes()==original
    print("native duplicate alias first open",mode,result,flush=True)
    if mode=="A":
        (root/"duplicate-first-result.json").write_text(json.dumps(result),encoding="utf-8")
        offset=args.trace.stat().st_size
        print("native duplicate alias baseline second A open begins",flush=True)
        try:
            call("project_action",action="open",path=str(path))
        except http.client.RemoteDisconnected:
            deadline=time.monotonic()+5
            while not process_exited() and time.monotonic()<deadline:
                time.sleep(.1)
            assert process_exited(),"connection closed but editor still active"
            tail=args.trace.read_bytes()[offset:].decode(errors="replace")
            assert re.search(r"^SPARSE_CONTRACT_ORPHAN_DESTROY missing_timeline=-?\d+ keyframe=\d+$",tail,re.M),tail
            print("native duplicate alias baseline A-to-A failed during orphan keyframe teardown",flush=True)
        else:
            raise AssertionError("native duplicate baseline A-to-A did not fail at teardown")
    else:
        expected=json.loads((root/"duplicate-first-result.json").read_text())
        assert result==expected,(result,expected)
        print("native duplicate alias first-open sparse/dense outputs exact",flush=True)
