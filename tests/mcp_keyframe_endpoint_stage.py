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

with tempfile.TemporaryDirectory(prefix="native-endpoint-sample-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="endpoint sample",folder=str(root/"project"))
    cube=call("create_object",type="cube",name="animated seed")["save_id"]
    for frame,x,z,alpha,rot,color in ((0,0,0,1,0,0x3355ee),(20,12,10,.7,30,0x55ee33),(40,0,0,1,0,0xee5533)):
        call("add_keyframe",save_id=cube,frame=frame,values={
            "POS_X":x,"POS_Z":z,"ALPHA":alpha,"ROT_Y":rot,"RGB_MUL":color,
            "SCA_X":1+frame/100,"ROUGHNESS":.3+frame/100,"TRANSITION":"linear"})
    call("set_keyframe_channel_curve",save_id=cube,frame=0,channel="POS_X",ease_in=[.2,.8],ease_out=[.7,.1])
    limited=call("create_object",type="cube",name="limited transform")["save_id"]
    for frame,x in ((0,0),(40,40)):
        call("add_keyframe",save_id=limited,frame=frame,values={"POS_X":x,"POS_Z":-20,"TRANSITION":"linear"})
    lim=call("add_modifier",save_id=limited,modifier="limit_pos")["modifier_save_id"]
    call("set_timeline_values",save_id=lim,frame=0,values={"LIMIT_POS_MAX_ENABLED_X":True,"LIMIT_POS_MAX_X":10})
    camera=call("create_object",type="camera",name="endpoint camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-510,180],target=[0,0,90])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    call("set_playback",marker=0,playing=False)
    path=Path(call("project_action",action="save")["path"])
    doc=json.loads(path.read_bytes())
    records={t["id"]:t for t in doc["timelines"]}
    seed=records[cube]
    assert len(seed["keyframes"])==3,seed
    occupied=set(records)
    root_parent=seed.get("parent")
    root_index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==root_parent)+1
    clones=[]
    for n in range(520):
        new=idsafe(cube)
        while new in occupied: new=idsafe(cube)
        occupied.add(new)
        t=copy.deepcopy(seed)
        t["id"]=new
        t["parent_tree_index"]=root_index+n
        t["name"]="sample "+str(n)
        for key in t["keyframes"].values():
            key["POS_X"]=key.get("POS_X",0)+(n%26-13)*14
            key["POS_Z"]=key.get("POS_Z",0)+(n//26)*10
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
    assert len(loaded)>=520,len(loaded)
    call("set_playback",marker=0,playing=False)
    near(call("get_timeline",save_id=clones[0]["id"])["world_pos"],[-182,0,0])
    call("set_playback",marker=20,playing=False)
    near(call("get_timeline",save_id=clones[0]["id"])["world_pos"],[-170,0,10])
    near(call("get_timeline",save_id=limited)["world_pos"],[10,0,-20])
    call("set_playback",marker=0,playing=False)
    order=(True,False,False,True,False,True,True,False)
    frames=(1,5,9,15,20,28,35,9,2)
    for playing in (False,True):
        expected=None
        for legacy in (True,False):
            call("set_playback",marker=0,playing=playing)
            states=[]
            for frame in frames:
                meta=call("set_playback",marker=frame,playing=playing,native_endpoint_legacy=legacy,native_endpoint_oracle=True)
                assert meta["calls"]>500 and meta["resolves"]>0 and meta["batches"]>0,meta
                states.append(meta["state"])
            if expected is None: expected=states
            assert states==expected,(playing,states,expected)
        rows=[]
        for trial,legacy in enumerate((True,False)+order):
            call("set_playback",marker=0,playing=playing)
            phase=wall=0.0
            calls=resolves=batches=0
            for frame in frames:
                start=time.perf_counter_ns()
                meta=call("set_playback",marker=frame,playing=playing,native_endpoint_legacy=legacy)
                wall+=(time.perf_counter_ns()-start)/1e6
                phase+=meta["ms"]; calls+=meta["calls"]; resolves+=meta["resolves"]; batches+=meta["batches"]
            assert calls>500 and resolves>0 and batches>0
            if legacy: assert resolves>=calls,(calls,resolves,batches)
            else: assert resolves<=2*batches,(calls,resolves,batches)
            if trial>=2:
                rows.append((legacy,phase,wall,calls,resolves,batches))
                print("native endpoint playback trial",playing,"legacy" if legacy else "direct",phase,wall,calls,resolves,batches,flush=True)
        for legacy in (True,False):
            selected=[r for r in rows if r[0]==legacy]
            print("native endpoint playback median",playing,"legacy" if legacy else "direct",
                  *[statistics.median(r[i] for r in selected) for i in range(1,6)],flush=True)
    call("set_playback",marker=0,playing=True)
    time.sleep(.3)
    assert call("get_app_state")["timeline_marker"]>0
    call("set_playback",marker=0,playing=False)
    before=call("get_app_state")
    expected=None
    rows=[]
    for trial,legacy in enumerate((True,False)+order):
        outputs=[]
        phase=animate=total=wall=0.0
        calls=resolves=batches=0
        for frame in (1,10,25):
            start=time.perf_counter_ns()
            result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="quick",
                        width=960,height=540,frame=frame,remove_background=True,profile=True,
                        native_endpoint_legacy=legacy,native_endpoint_oracle=trial<2)
            wall+=(time.perf_counter_ns()-start)/1e6
            meta=json.loads(result["content"][0]["text"])
            metrics=meta["native_endpoint"]
            png=base64.b64decode(result["content"][1]["data"],validate=True)
            assert meta["width"]==960 and meta["height"]==540 and meta["bytes"]==len(png)
            outputs.append((hashlib.sha256(png).hexdigest(),metrics.get("state")))
            phase+=metrics["ms"]; calls+=metrics["calls"]; resolves+=metrics["resolves"]; batches+=metrics["batches"]
            animate+=meta["timing_ms"]["animate"]; total+=meta["timing_ms"]["total"]
        assert len({x[0] for x in outputs})>=2,outputs
        if expected is None: expected=outputs
        assert [x[0] for x in outputs]==[x[0] for x in expected],(trial,outputs,expected)
        if trial<2: assert outputs==expected,(trial,outputs,expected)
        assert calls>500 and resolves>0 and batches>0
        if legacy: assert resolves>=calls,(calls,resolves,batches)
        else: assert resolves<=2*batches,(calls,resolves,batches)
        if trial>=2:
            rows.append((legacy,phase,animate,total,wall,calls,resolves,batches))
            print("native endpoint preview trial","legacy" if legacy else "direct",phase,animate,total,wall,calls,resolves,batches,flush=True)
    for legacy in (True,False):
        selected=[r for r in rows if r[0]==legacy]
        print("native endpoint preview median","legacy" if legacy else "direct",
              *[statistics.median(r[i] for r in selected) for i in range(1,8)],flush=True)
    state=call("get_app_state")
    for k in ("active_camera_save_id","project_changed","project_video_width","project_video_height","timeline_marker","project_tempo"):
        assert state[k]==before[k],(k,state[k],before[k])
    assert path.read_bytes()==source
    call("set_timeline_values",save_id=cube,frame=20,values={"POS_X":18})
    call("set_playback",marker=20,playing=False)
    near(call("get_timeline",save_id=cube)["world_pos"],[18,0,10])
    call("history_action",action="undo")
    call("set_playback",marker=20,playing=False)
    near(call("get_timeline",save_id=cube)["world_pos"],[12,0,10])
    call("history_action",action="redo")
    call("set_playback",marker=20,playing=False)
    near(call("get_timeline",save_id=cube)["world_pos"],[18,0,10])
    call("history_action",action="undo")
    assert path.read_bytes()==source
    print("native endpoint sample: exact animated playback, curves, clamp, PNG and history passed",flush=True)
