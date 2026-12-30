import argparse
import base64
import copy
import hashlib
import json
import os
from pathlib import Path
import statistics
import tempfile
import time
import urllib.request
import uuid

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",type=int,required=True)
args=parser.parse_args()
url=f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid=0
control=Path(os.environ["MINEIMATOR_NATIVE_JSON_PREFIX_DIR"])

def call(name,/,*,raw=False,**arguments):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                     "params":{"name":name,"arguments":arguments}}).encode()
    req=urllib.request.Request(url,data,{"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=180) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,arguments,result)
    return result if raw else json.loads(result["content"][0]["text"])

def idle():
    end=time.monotonic()+120
    while time.monotonic()<end:
        app=call("get_app_state")
        if app["assets_ready"] and not app["window_state"] and call("render_queue_status")["editor_idle"]: return
        time.sleep(.1)
    raise AssertionError("editor not ready")

def registry():
    loaded={}
    offset=0
    while offset is not None:
        page=call("list_timelines",compact=True,limit=256,offset=offset)
        loaded.update({t["save_id"]:t for t in page["timelines"]})
        offset=page["page"]["next_offset"]
    return loaded

def preview(camera):
    reply=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="quick",
               width=960,height=540,frame=6,remove_background=True)
    meta=json.loads(reply["content"][0]["text"])
    png=base64.b64decode(reply["content"][1]["data"],validate=True)
    assert meta["width"]==960 and meta["height"]==540 and meta["bytes"]==len(png)
    return hashlib.sha256(png).hexdigest()

def save(path,legacy):
    mode=control/"control"
    result=control/"result.json"
    result.unlink(missing_ok=True)
    mode.write_text(("legacy" if legacy else "direct")+"\n"+path.resolve().as_posix()+"\n",encoding="utf-8")
    try:
        start=time.perf_counter_ns()
        saved=call("project_action",action="save")
        wall=(time.perf_counter_ns()-start)/1e6
    finally:
        mode.unlink(missing_ok=True)
    assert saved["saved"] and Path(saved["path"]).resolve()==path.resolve()
    assert result.is_file(),("missing native JSON metrics",path)
    metrics=json.loads(result.read_bytes())
    assert metrics["saved"] and metrics["oracle"] and metrics["legacy"]==legacy and metrics["calls"]>0,metrics
    if legacy: assert metrics["fast"]==0,metrics
    else: assert metrics["fast"]>0,metrics
    return path.read_bytes(),metrics,wall

def benchmark(path,label,large):
    expected=None
    rows=[]
    order=(True,False,False,True,False,True,True,False)
    for trial,legacy in enumerate((True,False)+order):
        data,metrics,wall=save(path,legacy)
        if expected is None: expected=data
        assert data==expected,(label,trial,hashlib.sha256(data).hexdigest(),hashlib.sha256(expected).hexdigest())
        if large:
            assert metrics["calls"]>=30000,metrics
            if not legacy: assert metrics["fast"]>=metrics["calls"]*.99,metrics
        if trial>=2:
            row=(legacy,metrics["prefix_ms"],metrics["save_ms"],wall,metrics["calls"],metrics["fast"])
            rows.append(row)
            print("native json prefix trial",label,"legacy" if legacy else "direct",*row[1:],flush=True)
    medians={}
    for legacy in (True,False):
        selected=[r for r in rows if r[0]==legacy]
        medians[legacy]=[statistics.median(r[i] for r in selected) for i in range(1,6)]
        print("native json prefix median",label,"legacy" if legacy else "direct",*medians[legacy],flush=True)
    assert medians[True][3]==medians[False][3],medians
    return expected

with tempfile.TemporaryDirectory(prefix="native-json-prefix-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="json prefix",folder=str(root/"project"))
    camera=call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-180,50],target=[0,0,20])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    cube=call("create_object",type="cube",name="animated seed",values={"SCA_X":5,"SCA_Y":5,"SCA_Z":5})["save_id"]
    for i,frame in enumerate(range(0,24,3)):
        call("add_keyframe",save_id=cube,frame=frame,values={"POS_X":i*2.125,"POS_Y":i*.25,"POS_Z":i*.5,
            "ROT_X":i*1.125,"ROT_Y":i*2.25,"ROT_Z":i*3.5,"SCA_X":5.+i*.125,"SCA_Y":5.,"SCA_Z":5.,
            "RGB_MUL":0xe05533 if i%2 else 0x33aaff,"TRANSITION":"linear"})
    label='frame "quote" \\ tab\t line\n unicode \u00e9\u6c34\U0001f680'
    text=call("create_object",type="text",name=label,text=label)["save_id"]
    call("add_keyframe",save_id=text,frame=0,values={"TEXT":label,"POS_X":200})
    call("set_playback",marker=0,playing=False)
    path=Path(call("project_action",action="save")["path"])
    tiny=benchmark(path,"tiny",False)
    doc=json.loads(tiny)
    records={t["id"]:t for t in doc["timelines"]}
    seed=records[cube]
    assert len(seed["keyframes"])==8,seed
    occupied=set(records)
    parent=seed.get("parent")
    index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==parent)+1
    for i in range(1200):
        sid=uuid.uuid4().hex[:len(cube)]
        while sid in occupied: sid=uuid.uuid4().hex[:len(cube)]
        occupied.add(sid)
        item=copy.deepcopy(seed)
        item["id"]=sid
        item["name"]=label+str(i)
        item["parent_tree_index"]=index+i
        item["hide"]=int(i>=64)
        for key in item["keyframes"].values():
            key["POS_X"]=key.get("POS_X",0)+(i%16-8)*18
            key["POS_Y"]=key.get("POS_Y",0)+220+(i//16)*18
            key["SCA_X"]=key["SCA_Y"]=key["SCA_Z"]=1
        doc["timelines"].append(item)
    authored=json.dumps(doc).encode()
    path.write_bytes(authored)
    assert call("project_action",action="open",path=str(path))["loaded"]
    idle()
    assert not (occupied-set(registry()))
    canonical=benchmark(path,"large",True)
    saved=json.loads(canonical)
    assert len(saved["timelines"])==len(occupied)
    assert sum(len(t.get("keyframes",{})) for t in saved["timelines"])>=9600
    assert path.read_bytes()==canonical
    image=preview(camera)
    assert path.read_bytes()==canonical
    assert call("project_action",action="open",path=str(path))["loaded"]
    idle()
    assert not (occupied-set(registry()))
    assert preview(camera)==image
    assert save(path,False)[0]==canonical==save(path,True)[0]
    print("native json prefix exact tiny and large canonical saves, 9600 keys, buffer fallback, PNG and reopen passed",flush=True)
