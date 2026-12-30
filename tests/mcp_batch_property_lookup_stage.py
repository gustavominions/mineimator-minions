import argparse
import json
from pathlib import Path
import statistics
import tempfile
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",type=int,required=True)
args=parser.parse_args()
url=f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid=0

def call(name,/,*,error=False,**arguments):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                     "params":{"name":name,"arguments":arguments}}).encode()
    req=urllib.request.Request(url,data,{"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=120) as response:
        result=json.load(response)["result"]
    assert result.get("isError",False)==error,(name,result)
    if error:
        return result
    return json.loads(result["content"][0]["text"])

def keys(sid):
    data=call("get_timeline",save_id=sid)
    return {item["frame"]:item["values"] for item in data["keyframes"]}

def object_json(node,sid):
    if isinstance(node,dict):
        if node.get("id")==sid:
            yield node
        for value in node.values():
            yield from object_json(value,sid)
    elif isinstance(node,list):
        for value in node:
            yield from object_json(value,sid)

def frames(phase):
    result=[]
    for i in range(256):
        values={
            "pos_x" if i%2 else "POS_X":i*2+phase*3,
            "POS_Y":(i%41)+phase*2,
            "POS_Z":(i%53)+phase,
            "ROT_X":(i%90)+phase,
            "ROT_Y":(i%80)+phase,
            "ROT_Z":(i%70)+phase,
            "SCA_X":1+phase*.25,
            "SCA_Y":2+phase*.25,
            "SCA_Z":3+phase*.25,
            "ALPHA":.8-phase*.1,
            "RGB_MUL":"#B63277" if phase else "#3478C0",
            "EMISSIVE":.2+phase*.1,
        }
        result.append({"frame":i*3,"values":values})
    return result

with tempfile.TemporaryDirectory(prefix="native-batch-lookup-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="batch-lookup",folder=str(root/"project"))
    sid=call("create_object",type="cube",name="animated target")["save_id"]
    other=call("create_object",type="cube",name="unrelated target")["save_id"]
    call("add_keyframe",save_id=other,frame=0,values={"POS_X":79})
    other_before=keys(other)
    base=frames(0)
    target=frames(1)
    first=call("set_keyframes",save_id=sid,include_values=True,native_lookup_legacy=True,keyframes=base)
    assert first["completed"]==256 and first["undo_grouped"] is False
    stable_ids={item["frame"]:item["keyframe_id"] for item in first["keyframes"]}
    baseline=keys(sid)
    assert len(stable_ids)==len(baseline)==256
    order=(True,False,False,True,False,True,True,False)
    expected=None
    expected_saved=None
    rows=[]
    for trial,legacy in enumerate((True,False)+order):
        call("set_keyframes",save_id=sid,include_values=False,native_lookup_legacy=True,keyframes=base)
        assert keys(sid)==baseline
        t=time.perf_counter_ns()
        result=call("set_keyframes",save_id=sid,include_values=True,native_lookup_legacy=legacy,keyframes=target)
        wall=(time.perf_counter_ns()-t)/1e6
        lookups=result.pop("native_lookup_calls")
        validation=result.pop("native_validation_ms")
        assert lookups==(256*12 if legacy else 13),(legacy,lookups)
        assert result["completed"]==256 and result["undo_grouped"] is False
        assert all(item["created"] is False and stable_ids[item["frame"]]==item["keyframe_id"] for item in result["keyframes"])
        actual=keys(sid)
        assert actual=={item["frame"]:item["values"] for item in result["keyframes"]}
        assert actual[0]["POS_X"]==3 and actual[765]["POS_X"]==513
        assert keys(other)==other_before
        saved=Path(call("project_action",action="save")["path"])
        current_saved=list(object_json(json.loads(saved.read_bytes()),sid))
        assert len(current_saved)==1
        if expected is None:
            expected=result
            expected_saved=current_saved
        assert result==expected and current_saved==expected_saved
        if trial>=2:
            rows.append((legacy,validation,wall,lookups))
            print("native batch property lookup trial",trial-2,"legacy" if legacy else "direct",f"validation_ms {validation:.6f} wall_ms {wall:.6f} lookups {lookups}",flush=True)
    assert [r[0] for r in rows]==list(order)
    for legacy in (True,False):
        selected=[r for r in rows if r[0]==legacy]
        print("native batch property lookup median","legacy" if legacy else "direct",
              *[f"{statistics.median(r[i] for r in selected):.6f}" for i in (1,2,3)],flush=True)
    before=keys(sid)
    for legacy in (True,False):
        call("set_keyframes",save_id=sid,error=True,native_lookup_legacy=legacy,keyframes=[
            {"frame":0,"values":{"POS_X":99}},
            {"frame":3,"values":{"POS_X":8,"pos_x":9}}])
        assert keys(sid)==before
        call("set_keyframes",save_id=sid,error=True,native_lookup_legacy=legacy,keyframes=[
            {"frame":0,"values":{"POS_X":99}},
            {"frame":3,"values":{"NoSuchNativeProperty":8}}])
        assert keys(sid)==before
    # The same native per-frame undo/redo remains in use.
    call("history_action",action="undo")
    undone=keys(sid)
    assert undone[765]==baseline[765],(undone[765],baseline[765])
    assert all(undone[f]==before[f] for f in before if f!=765)
    call("history_action",action="redo")
    assert keys(sid)==before and keys(other)==other_before
print("native batch property lookup: exact keyframe ids, values, history and validation passed",flush=True)
