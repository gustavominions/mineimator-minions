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
control=Path(os.environ["MINEIMATOR_NATIVE_INDENT_DIR"])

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

def measured(path,legacy,name,**arguments):
    selector=control/"control"
    result=control/"result.json"
    result.unlink(missing_ok=True)
    nonce=uuid.uuid4().hex
    selector.write_bytes((("legacy" if legacy else "direct")+"\n"+path.as_posix()+"\n"+nonce+"\n").encode())
    try:
        start=time.perf_counter_ns()
        call(name,**arguments)
        wall=(time.perf_counter_ns()-start)/1e6
    finally:
        selector.unlink(missing_ok=True)
    assert result.is_file(),("missing native indent metrics",name,path)
    m=json.loads(result.read_bytes())
    assert m["nonce"]==nonce and m["oracle"] and m["legacy"]==legacy and m["calls"]>0 and m["roots"]>0,m
    assert len(m["digest"])==64,m
    if legacy: assert m["rejects"]==0,m
    return m,wall

def canonical(path):
    assert call("project_action",action="save")["saved"]
    return path.read_bytes()

def bench(path,tag,cube,a,b,camera,large):
    before=canonical(path)
    image=preview(camera)
    moved_digest=restored_digest=moved_bytes=None
    order=(True,False,False,True,False,True,True,False)
    rows=[]
    for trial,legacy in enumerate((True,False)+order):
        move,wall=measured(path,legacy,"set_timeline_parent",save_id=cube,parent_save_id=b,space="local")
        assert call("get_timeline",save_id=cube)["parent_save_id"]==b
        data=canonical(path)
        if moved_digest is None: moved_digest,moved_bytes=move["digest"],data
        assert move["digest"]==moved_digest and data==moved_bytes,(tag,trial,move)
        undo,undo_wall=measured(path,legacy,"history_action",action="undo")
        assert call("get_timeline",save_id=cube)["parent_save_id"]==a
        if restored_digest is None: restored_digest=undo["digest"]
        assert undo["digest"]==restored_digest and canonical(path)==before,(tag,trial,undo)
        assert moved_digest!=restored_digest
        for m in (move,undo):
            if large:
                assert m["calls"]>=5000,m
                if legacy: assert m["comparisons"]>=1000000,m
                else: assert m["rejects"]>=m["calls"]*.98 and m["comparisons"]<100000,m
        if trial>=2:
            row=(legacy,move["prefix_ms"],move["root_ms"],wall,undo["root_ms"],undo_wall,move["calls"],move["comparisons"],move["rejects"])
            rows.append(row)
            print("native hierarchy indent trial",tag,"legacy" if legacy else "direct",*row[1:],flush=True)
    for legacy in (True,False):
        selected=[r for r in rows if r[0]==legacy]
        print("native hierarchy indent median",tag,"legacy" if legacy else "direct",*[statistics.median(r[i] for r in selected) for i in range(1,9)],flush=True)
    assert preview(camera)==image and canonical(path)==before
    return before,image

with tempfile.TemporaryDirectory(prefix="native-hierarchy-indent-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="hierarchy indent",folder=str(root/"project"))
    camera=call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-180,50],target=[0,0,20])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    outer=call("create_object",type="folder",name="outer rig")["save_id"]
    a=call("create_object",type="folder",name="group a",parent_save_id=outer)["save_id"]
    b=call("create_object",type="folder",name="group b",parent_save_id=outer)["save_id"]
    cube=call("create_object",type="cube",name="animated seed",parent_save_id=a,
              values={"SCA_X":5,"SCA_Y":5,"SCA_Z":5})["save_id"]
    call("add_keyframe",save_id=cube,frame=0,values={"POS_X":0,"RGB_MUL":0xe05533,"TRANSITION":"linear"})
    call("add_keyframe",save_id=cube,frame=12,values={"POS_X":10,"RGB_MUL":0x33aaff})
    call("set_playback",marker=0,playing=False)
    path=Path(call("project_action",action="save")["path"])
    tiny,_=bench(path,"tiny",cube,a,b,camera,False)
    doc=json.loads(tiny)
    records={t["id"]:t for t in doc["timelines"]}
    group=records[a]
    seed=records[cube]
    occupied=set(records)
    group_index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==outer)+1
    def clone(record,parent,index,name):
        sid=uuid.uuid4().hex[:len(record["id"])]
        while sid in occupied: sid=uuid.uuid4().hex[:len(record["id"])]
        occupied.add(sid)
        item=copy.deepcopy(record)
        item.update(id=sid,parent=parent,parent_tree_index=index,name=name)
        doc["timelines"].append(item)
        return item
    for i in range(700):
        g=clone(group,outer,group_index+i,"rig "+str(i))
        for j in range(8):
            t=clone(seed,g["id"],j,"part "+str(j))
            t["hide"]=int(i>=8)
            for key in t["keyframes"].values():
                key["POS_X"]=key.get("POS_X",0)+(j-4)*18
                key["POS_Y"]=key.get("POS_Y",0)+220+i*18
                key["SCA_X"]=key["SCA_Y"]=key["SCA_Z"]=1
    path.write_text(json.dumps(doc),encoding="utf-8")
    assert call("project_action",action="open",path=str(path))["loaded"]
    idle()
    loaded=registry()
    assert not (occupied-set(loaded)),(len(occupied),len(loaded))
    saved,image=bench(path,"large",cube,a,b,camera,True)
    assert path.read_bytes()==saved
    assert call("project_action",action="open",path=str(path))["loaded"]
    idle()
    assert not (occupied-set(registry()))
    assert preview(camera)==image and canonical(path)==saved
    print("native hierarchy indent exact tiny and wide 700x8 rig, native tree digest, canonical reparent undo, PNG and reopen passed",flush=True)
