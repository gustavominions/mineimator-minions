import argparse
import base64
import copy
import hashlib
import json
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
        if call("render_queue_status")["editor_idle"]: return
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

def save(legacy,oracle=False,fixture=False):
    start=time.perf_counter_ns()
    saved=call("project_action",action="save",native_tree_legacy=legacy,native_tree_oracle=oracle,
               native_tree_fixture=fixture)
    wall=(time.perf_counter_ns()-start)/1e6
    assert saved["saved"]
    if fixture: assert saved["native_tree_fixture"],saved
    metrics=saved["native_tree"]
    assert metrics["mismatch"]==0 and metrics["queries"]>0,metrics
    assert metrics["linear"]+metrics["indexed"]==metrics["queries"],metrics
    if legacy: assert metrics["indexed"]==metrics["build"]==0,metrics
    return Path(saved["path"]).read_bytes(),metrics,wall

def order_map(data):
    by_parent={}
    for t in json.loads(data)["timelines"]:
        by_parent.setdefault(t.get("parent"),[]).append((t["parent_tree_index"],t["id"]))
    return {parent:[sid for _,sid in sorted(items)] for parent,items in by_parent.items()}

def benchmark(label,large):
    expected=None
    oracle_data,oracle,_=save(False,oracle=True,fixture=True)
    rows=[]
    order=(True,False,False,True,False,True,True,False)
    for trial,legacy in enumerate((True,False)+order):
        data,metrics,wall=save(legacy)
        if expected is None: expected=data
        assert data==expected==oracle_data,(label,trial,hashlib.sha256(data).hexdigest(),hashlib.sha256(expected).hexdigest())
        if large:
            assert metrics["queries"]>=4200,metrics
            if not legacy:
                assert metrics["indexed"]>=4000 and metrics["build"]>=4200 and metrics["invalid"]==0,metrics
        else:
            assert metrics["indexed"]==metrics["build"]==0,metrics
        if trial>=2:
            row=(legacy,metrics["ms"],metrics["save_ms"],wall,metrics["queries"],metrics["linear"],
                 metrics["scan"],metrics["indexed"],metrics["build"])
            rows.append(row)
            print("native sibling save trial",label,"legacy" if legacy else "direct",*row[1:],flush=True)
    medians={}
    for legacy in (True,False):
        sel=[r for r in rows if r[0]==legacy]
        median=[statistics.median(r[i] for r in sel) for i in range(1,9)]
        medians[legacy]=median
        print("native sibling save median",label,"legacy" if legacy else "direct",*median,flush=True)
    assert medians[True][3]==medians[False][3],medians
    if large:
        assert medians[False][5]+medians[False][7] < medians[True][5]/2,medians
    return expected

with tempfile.TemporaryDirectory(prefix="native-sibling-save-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="sibling save",folder=str(root/"project"))
    camera=call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-280,100],target=[0,0,30])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    root_seed=call("create_object",type="controller",name="root seed")["save_id"]
    group=call("create_object",type="folder",name="large group")["save_id"]
    other=call("create_object",type="folder",name="other group")["save_id"]
    child_seed=call("create_object",type="controller",name="child seed",parent_save_id=group)["save_id"]
    cube=call("create_object",type="cube",name="animated cube")["save_id"]
    call("add_keyframe",save_id=cube,frame=0,values={"POS_X":0,"POS_Z":0,"RGB_MUL":0xe05533,"TRANSITION":"linear"})
    call("add_keyframe",save_id=cube,frame=12,values={"POS_X":10,"POS_Z":5,"RGB_MUL":0x33aaff})
    call("set_playback",marker=0,playing=False)
    path=Path(call("project_action",action="save")["path"])
    benchmark("tiny",False)
    doc=json.loads(path.read_bytes())
    records={t["id"]:t for t in doc["timelines"]}
    occupied=set(records)
    clones=[]
    def clone(seed,index,name):
        sid=uuid.uuid4().hex[:len(seed)]
        while sid in occupied: sid=uuid.uuid4().hex[:len(seed)]
        occupied.add(sid)
        item=copy.deepcopy(records[seed])
        item["id"]=sid
        item["name"]=name
        item["parent_tree_index"]=index
        clones.append(item)
        return item
    root_parent=records[root_seed].get("parent")
    root_index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==root_parent)+1
    child_index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==group)+1
    for n in range(3000):
        clone(root_seed,root_index+n,"root rig "+str(n))
    child_clones=[]
    for n in range(1200):
        child_clones.append(clone(child_seed,child_index+n,"child rig "+str(n)))
    for n in range(96):
        t=clone(cube,root_index+3000+n,"animated prop "+str(n))
        for key in t["keyframes"].values():
            key["POS_X"]=key.get("POS_X",0)+(n%16-8)*11
            key["POS_Z"]=key.get("POS_Z",0)+(n//16)*10
    doc["timelines"].extend(clones)
    assert len(occupied)==len(records)+len(clones)
    authored=json.dumps(doc).encode()
    path.write_bytes(authored)
    assert call("project_action",action="open",path=str(path))["loaded"]
    idle()
    loaded=registry()
    assert not (occupied-set(loaded)),(len(occupied),len(loaded))
    for t in child_clones: assert loaded[t["id"]]["parent_save_id"]==group,t
    expected_order=order_map(authored)
    canonical=benchmark("large",True)
    assert order_map(canonical)==expected_order
    assert path.read_bytes()==canonical
    image=preview(camera)
    assert path.read_bytes()==canonical
    assert call("project_action",action="open",path=str(path))["loaded"]
    idle()
    assert not (occupied-set(registry()))
    assert preview(camera)==image
    reopened,_,_=save(False,oracle=True)
    assert reopened==canonical,(hashlib.sha256(reopened).hexdigest(),hashlib.sha256(canonical).hexdigest())
    target=child_clones[len(child_clones)//2]["id"]
    before_order=order_map(canonical)
    call("set_timeline_parent",save_id=target,parent_save_id=other,space="local")
    assert registry()[target]["parent_save_id"]==other
    moved,_,_=save(True)
    moving,_,_=save(False,oracle=True)
    assert moved==moving
    moved_order=order_map(moved)
    assert moved_order[group]==[sid for sid in before_order[group] if sid!=target]
    assert moved_order[other][-1]==target
    call("history_action",action="undo")
    assert registry()[target]["parent_save_id"]==group
    undone,_,_=save(True)
    assert save(False,oracle=True)[0]==undone
    assert order_map(undone)==before_order
    assert preview(camera)==image
    call("history_action",action="redo")
    assert registry()[target]["parent_save_id"]==other
    assert order_map(save(False,oracle=True)[0])==moved_order
    call("history_action",action="undo")
    assert order_map(save(False,oracle=True)[0])==before_order
    print("native sibling save: exact tiny and large canonical bytes, registered order, PNG, reopen and reparent history passed",flush=True)
