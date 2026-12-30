import argparse
import base64
import hashlib
import json
from pathlib import Path
import statistics
import copy
import uuid
import tempfile
import time
import urllib.request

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
    with urllib.request.urlopen(req,timeout=120) as response:
        result=json.load(response)["result"]
    assert not result.get("isError"),(name,arguments,result)
    return result if raw else json.loads(result["content"][0]["text"])



def idle():
    limit=time.monotonic()+90
    while time.monotonic()<limit:
        if call("render_queue_status")["editor_idle"]:
            return
        time.sleep(.1)
    raise AssertionError("editor not ready")

def near(a,b):
    assert max(abs(x-y) for x,y in zip(a,b)) < 1e-6,(a,b)

def idsafe(old):
    return uuid.uuid4().hex[:len(old)]

with tempfile.TemporaryDirectory(prefix="native-matrix-order-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="matrix order",folder=str(root/"project"))
    a=call("create_object",type="controller",name="target a")["save_id"]
    b=call("create_object",type="controller",name="target b")["save_id"]
    for sid,x in ((a,-15),(b,20)):
        for frame,shift in ((0,0),(40,30)):
            call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":x+shift,"POS_Z":2,"TRANSITION":"linear"})
    controller=call("create_object",type="controller",name="rig seed")["save_id"]
    cube=call("create_object",type="cube",name="cube seed",parent_save_id=controller,
              values={"POS_X":3,"POS_Z":4})["save_id"]
    mod=call("add_modifier",save_id=controller,modifier="copy_pos")["modifier_save_id"]
    for frame,sid in ((0,a),(20,b)):
        call("set_timeline_values",save_id=mod,frame=frame,values={"POS_TARGET":sid,"COPY_POS_BLEND":1,
            "COPY_POS_X":True,"COPY_POS_Y":True,"COPY_POS_Z":True,"COPY_POS_CHILD":False,
            "COPY_POS_OFFSET_X":0,"COPY_POS_OFFSET_Y":0,"COPY_POS_OFFSET_Z":0})
    camera=call("create_object",type="camera",name="matrix camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-320,100],target=[0,0,30])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    call("set_playback",marker=0,playing=False)
    near(call("get_timeline",save_id=controller)["world_pos"],[-15,0,2])
    near(call("get_timeline",save_id=cube)["world_pos"],[-12,0,6])
    call("set_playback",marker=20,playing=False)
    near(call("get_timeline",save_id=controller)["world_pos"],[35,0,2])
    path=Path(call("project_action",action="save")["path"])
    doc=json.loads(path.read_bytes())
    records={t["id"]:t for t in doc["timelines"]}
    occupied=set(records)
    root_parent=records[controller].get("parent")
    root_index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==root_parent)+1
    clones=[]
    for n in range(180):
        remap={}
        for sid in (controller,cube,mod):
            new=idsafe(sid)
            while new in occupied: new=idsafe(sid)
            occupied.add(new)
            remap[sid]=new
        for sid in (controller,cube,mod):
            t=copy.deepcopy(records[sid])
            t["id"]=remap[sid]
            t["name"]="matrix "+str(n)+" "+str(sid)
            if t.get("parent") in remap: t["parent"]=remap[t["parent"]]
            if sid==controller: t["parent_tree_index"]=root_index+n
            if sid==cube:
                assert len(t["keyframes"])==1,t
                key=next(iter(t["keyframes"].values()))
                assert key["POS_X"]==3 and key["POS_Z"]==4,t
                key["POS_X"]=(n%18-9)*12
                key["POS_Z"]=(n//18)*10
            clones.append(t)
    doc["timelines"].extend(clones)
    path.write_text(json.dumps(doc),encoding="utf-8")
    source=path.read_bytes()
    assert call("project_action",action="open",path=str(path))["loaded"]
    idle()
    loaded={}
    offset=0
    while offset is not None:
        page=call("list_timelines",compact=True,limit=256,offset=offset)
        loaded.update({t["save_id"]:t for t in page["timelines"]})
        offset=page["page"]["next_offset"]
    missing={t["id"] for t in clones}-set(loaded)
    assert not missing,(len(loaded),len(missing),list(sorted(missing))[:10])
    for t in clones:
        if t.get("parent") in loaded:
            assert loaded[t["id"]].get("parent_save_id")==t["parent"],(t,loaded[t["id"]])
    assert len(loaded)>=540,len(loaded)
    call("set_playback",marker=0,playing=False)
    near(call("get_timeline",save_id=clones[1]["id"])["world_pos"],[-123,0,2])
    call("set_playback",marker=20,playing=False)
    near(call("get_timeline",save_id=clones[1]["id"])["world_pos"],[-73,0,2])
    call("set_playback",marker=0,playing=False)
    assert path.read_bytes()==source
    order=(True,False,False,True,False,True,True,False)
    for mode,sequence in (("warm",(1,3,5,8,10,3)),("cold",(1,20,21,1,20,21))):
        expected=None
        rows=[]
        for trial,legacy in enumerate((True,False)+order):
            call("set_playback",marker=0,playing=False)
            outputs=[]
            phase=wall=0.0
            calls=hits=builds=0
            for frame in sequence:
                start=time.perf_counter_ns()
                metrics=call("set_playback",marker=frame,playing=False,native_matrix_legacy=legacy)
                wall+=(time.perf_counter_ns()-start)/1e6
                phase+=metrics["ms"]
                calls+=metrics["calls"]; hits+=metrics["hits"]; builds+=metrics["builds"]
                outputs.append((metrics["order"],metrics["transforms"]))
            assert (calls>0 and builds>0) if legacy else (calls>0 and (hits>0 or mode=="cold")),(mode,legacy,calls,hits,builds)
            if not legacy and mode=="cold": assert builds>=2,(mode,builds)
            if not legacy and mode=="warm": assert builds==0,(mode,builds)
            if expected is None: expected=outputs
            assert outputs==expected,(mode,trial,outputs,expected)
            if trial>=2:
                rows.append((legacy,phase,wall,calls,hits,builds))
                print("native matrix playback trial",mode,"legacy" if legacy else "direct",phase,wall,calls,hits,builds,flush=True)
        for legacy in (True,False):
            selected=[r for r in rows if r[0]==legacy]
            print("native matrix playback median",mode,"legacy" if legacy else "direct",
                  *[statistics.median(r[i] for r in selected) for i in range(1,6)],flush=True)
    call("set_playback",marker=0,playing=False)
    before=call("get_app_state")
    expected=None
    rows=[]
    for trial,legacy in enumerate((True,False)+order):
        outputs=[]
        phase=animate=total=wall=0.0
        hits=builds=0
        for frame in (1,5,10):
            start=time.perf_counter_ns()
            result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="quick",
                        width=960,height=540,frame=frame,remove_background=True,profile=True,native_matrix_legacy=legacy)
            wall+=(time.perf_counter_ns()-start)/1e6
            meta=json.loads(result["content"][0]["text"])
            metrics=meta["native_matrix"]
            png=base64.b64decode(result["content"][1]["data"],validate=True)
            assert meta["width"]==960 and meta["height"]==540 and meta["bytes"]==len(png)
            outputs.append((hashlib.sha256(png).hexdigest(),metrics["order"],metrics["transforms"]))
            phase+=metrics["ms"]; hits+=metrics["hits"]; builds+=metrics["builds"]
            animate+=meta["timing_ms"]["animate"]; total+=meta["timing_ms"]["total"]
        assert len({x[0] for x in outputs})>=2,outputs
        if expected is None: expected=outputs
        assert outputs==expected,(trial,outputs,expected)
        assert builds>0 if legacy else hits>0 and builds==0,(legacy,hits,builds)
        if trial>=2:
            rows.append((legacy,phase,animate,total,wall,hits,builds))
            print("native matrix preview trial","legacy" if legacy else "direct",phase,animate,total,wall,hits,builds,flush=True)
    for legacy in (True,False):
        selected=[r for r in rows if r[0]==legacy]
        print("native matrix preview median","legacy" if legacy else "direct",
              *[statistics.median(r[i] for r in selected) for i in range(1,7)],flush=True)
    state=call("get_app_state")
    for k in ("active_camera_save_id","project_changed","project_video_width","project_video_height","timeline_marker","project_tempo"):
        assert state[k]==before[k],(k,state[k],before[k])
    assert path.read_bytes()==source
    call("set_timeline_flags",save_id=mod,hide=True)
    call("set_playback",marker=0,playing=False)
    near(call("get_timeline",save_id=controller)["world_pos"],[0,0,0])
    call("history_action",action="undo")
    call("set_playback",marker=0,playing=False)
    near(call("get_timeline",save_id=controller)["world_pos"],[-15,0,2])
    call("history_action",action="redo")
    call("set_playback",marker=0,playing=False)
    near(call("get_timeline",save_id=controller)["world_pos"],[0,0,0])
    call("history_action",action="undo")
    call("set_playback",marker=0,playing=False)
    near(call("get_timeline",save_id=controller)["world_pos"],[-15,0,2])
    assert path.read_bytes()==source
    print("native matrix order: exact warm and cold constraints, transforms, PNG and history passed",flush=True)
