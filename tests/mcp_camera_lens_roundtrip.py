import argparse
import base64
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib
from mcp_save_diagnostics import report_save_failure

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",type=int,required=True)
parser.add_argument("--output-directory",type=Path,required=True)
opts=parser.parse_args()
opts.output_directory.mkdir(parents=True,exist_ok=True)
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid=0

def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid+=1
    request=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(request,timeout=120) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    if error is not None:
        assert bool(result.get("isError"))==error,(name,args,result)
    if raw or result.get("isError"):
        return result
    return json.loads(result["content"][0]["text"])

def png_rgba(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    header = None
    compressed = bytearray()
    palette = b""
    transparency = b""
    while pos < len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        assert len(body) == length and zlib.crc32(kind + body) & 0xffffffff == struct.unpack_from(">I", data, pos + 8 + length)[0]
        pos += length + 12
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            compressed.extend(body)
        elif kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            transparency = body
        elif kind == b"IEND":
            break
    assert header is not None and pos == len(data)
    width, height, depth, color, compression, filtering, interlace = header
    assert (width, height) == (192, 128) and depth == 8 and (compression, filtering, interlace) == (0, 0, 0), header
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    previous = bytearray(stride)
    rgba = bytearray()
    for y in range(height):
        start = y * (stride + 1)
        mode = raw[start]
        assert 0 <= mode <= 4, mode
        row = bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if mode == 1:
                row[x] = (row[x] + a) & 255
            elif mode == 2:
                row[x] = (row[x] + b) & 255
            elif mode == 3:
                row[x] = (row[x] + ((a + b) // 2)) & 255
            elif mode == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[x] = (row[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        for x in range(0, stride, channels):
            value = row[x:x + channels]
            if color == 6:
                rgba.extend(value)
            elif color == 2:
                alpha = 0 if transparency and tuple(value) == struct.unpack(">HHH", transparency) else 255
                rgba.extend(value + bytes((alpha,)))
            elif color == 3:
                index = value[0]
                assert index * 3 + 3 <= len(palette)
                rgba.extend(palette[index * 3:index * 3 + 3])
                rgba.append(transparency[index] if index < len(transparency) else 255)
            elif color == 4:
                gray, alpha = value
                rgba.extend((gray, gray, gray, alpha))
            else:
                gray = value[0]
                alpha = 0 if transparency and gray == struct.unpack(">H", transparency)[0] else 255
                rgba.extend((gray, gray, gray, alpha))
        previous = row
    return bytes(rgba)


frames=(0,10,20,30)
raw_fov=(37.123456789,89.123456789,1.0,170.0)
disk_fov=(37.12346,89.12346,1.0,170.0)
modes=("standard","realistic")
def lens(camera,frame,gate=24):
    return call("get_camera_lens",camera_save_id=camera,frame=frame,sensor_height_mm=gate)
def target(camera,frame,gate=24):
    row=lens(camera,frame,gate)
    return {"camera_save_id":camera,"frame":frame,"focal_length_mm":row["focal_length_mm"],"sensor_height_mm":gate}
def fovs(camera):
    return tuple(lens(camera,frame)["vertical_fov"] for frame in frames)
def render(camera,frame,mode):
    row=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,renderer=mode,width=192,height=128,samples=2)
    data=base64.b64decode(row["content"][1]["data"],validate=True)
    return png_rgba(data)
def images(camera,keys=frames):
    return {(frame,mode):render(camera,frame,mode) for frame in keys for mode in modes}
def snapshot(ids):
    return {sid:[{key:value for key,value in row.items() if key!="selected"}
        for row in call("get_timeline",save_id=sid)["keyframes"]] for sid in ids}
def disk_values(path,camera):
    doc=json.loads(path.read_bytes())
    keys=next(row for row in doc["timelines"] if row["id"]==camera)["keyframes"]
    return tuple(keys[str(frame)]["CAM_FOV"] for frame in frames)
def save_exact(path,expected,label):
    result=call("project_action",action="save")
    after=None
    err=None
    try:
        after=path.read_bytes()
    except OSError as exc:
        err=repr(exc)
    if not result["saved"] or after!=expected:
        report_save_failure(result,expected,after,err,evidence_root=opts.output_directory,
            prefix="lens-"+label+"-",label="native lens exact save")
    return result["saved"] and after==expected
def state_isolated(before,after):
    assert before["timeline_marker"]==after["timeline_marker"] and before["selected_save_ids"]==after["selected_save_ids"]
def setup(base,label,check_lock=False):
    call("project_action",action="new",name=label,folder=str(base/label))
    camera=call("create_object",type="camera",name="precision camera",
        values={"POS_X":-80,"POS_Y":0,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":90})["save_id"]
    other=call("create_object",type="camera",name="control camera",
        values={"POS_X":-80,"POS_Y":32,"POS_Z":8,"ROT_Z":90,"CAM_FOV":60})["save_id"]
    cube=call("create_object",type="cube",name="subject",values={"POS_Z":8,"RGB_MUL":"#ff4030"})["save_id"]
    call("create_object",type="cube",name="framing subject",values={"POS_Y":24,"POS_Z":8,"RGB_MUL":"#20dd80"})
    call("set_environment",ground_show=False,sky_clouds_show=False)
    for frame,value in zip(frames,raw_fov):
        call("set_timeline_values",save_id=camera,frame=frame,values={"CAM_FOV":value,"TRANSITION":"linear"})
    assert fovs(camera)==raw_fov,(fovs(camera),raw_fov)
    ids=(camera,other,cube)
    if check_lock:
        assert call("set_timeline_flags",save_id=camera,lock=True)["lock"]
        locked=snapshot(ids)
        state=call("get_app_state")
        row=target(camera,0,12)
        assert lens(camera,0,12)["vertical_fov"]==raw_fov[0]
        call("set_camera_lens",error=True,**row)
        call("set_camera_lens_keys",error=True,targets=[target(other,0),row])
        assert snapshot(ids)==locked and call("get_app_state")==state
        assert not call("set_timeline_flags",save_id=camera,lock=False)["lock"]
        print("native camera locked lens read allowed and both mutations rejected atomically",flush=True)
    before_sentinel=snapshot(ids)
    call("set_timeline_values",save_id=cube,frame=0,values={"RGB_MUL":"#d06020"})
    call("set_playback",marker=5,playing=False)
    call("select_timelines",save_ids=[cube])
    before=snapshot(ids)
    sentinel_rows=[dict(row,values=dict(row["values"],RGB_MUL=0x2060D0)) if row["frame"]==0 else row
                   for row in before_sentinel[cube]]
    assert before_sentinel[cube]!=sentinel_rows and before[cube]==sentinel_rows
    assert all(before[sid]==before_sentinel[sid] for sid in ids if sid!=cube)
    saved=call("project_action",action="save")
    path=Path(saved["path"])
    assert saved["saved"] and path.is_file() and disk_values(path,camera)==disk_fov,(path,disk_values(path,camera))
    state=call("get_app_state")
    assert not state["project_changed"] and state["timeline_marker"]==5 and state["selected_save_ids"]==[cube]
    assert fovs(camera)==raw_fov and snapshot(ids)==before
    previous=path.read_bytes()
    stable=0
    for attempt in range(12):
        time.sleep(.25)
        saved=call("project_action",action="save")
        assert saved["saved"] and Path(saved["path"]).resolve()==path.resolve(),saved
        current=path.read_bytes()
        assert fovs(camera)==raw_fov and snapshot(ids)==before and call("get_app_state")==state
        assert disk_values(path,camera)==disk_fov
        if current==previous:
            stable+=1
        else:
            stable=0
            previous_difference=(previous,current)
        if stable==2:
            break
        previous=current
    if stable!=2:
        report_save_failure(saved,*previous_difference,evidence_root=opts.output_directory,
            prefix="lens-setup-"+label+"-",label="native lens setup exact save did not settle")
    assert stable==2,"native lens setup never reached stable exact save"
    print("native lens setup exact byte stability "+label+" after "+str(attempt+1)+" saves",flush=True)
    return camera,other,cube,ids,before_sentinel,before,path,current,state
def history_sentinel(ids,before_sentinel,expected,after,cube,state):
    call("history_action",action="undo")
    undo=snapshot(ids)
    call("history_action",action="redo")
    assert snapshot(ids)==after
    call("set_playback",marker=state["timeline_marker"],playing=False)
    call("select_timelines",save_ids=[cube])
    return undo==before_sentinel and after==expected
def strip(row):
    return {key:value for key,value in row.items() if key not in ("requested_focal_length_mm","changed")}
def safe_target_change(before,after,camera,allowed):
    assert set(before)==set(after)
    for sid in before:
        assert len(before[sid])==len(after[sid])
        for a,b in zip(before[sid],after[sid]):
            expected=dict(a)
            if sid==camera and a["frame"] in allowed:
                expected["values"]=dict(a["values"],CAM_FOV=b["values"]["CAM_FOV"])
            assert expected==b,(a,b)
def release(base):
    state=call("get_app_state")
    assert Path(state["project_folder"]).resolve().is_relative_to(base),state
    folder=Path(tempfile.mkdtemp(prefix=".lens-release-",dir=opts.output_directory.resolve())).resolve()
    assert not folder.is_relative_to(base)
    call("project_action",action="new",name="lens-release",folder=str(folder))
    deadline=time.monotonic()+30
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and not state["window_state"] and state["timeline_count"]==0 and not state["project_changed"] and Path(state["project_folder"]).resolve()==folder:
            return
        time.sleep(.25)
    raise AssertionError(("native lens disposable release not ready",state))

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-lens-roundtrip-") as tmp:
    base=Path(tmp).resolve()
    camera,other,cube,ids,sentinel,before,path,source,state=setup(base,"single",True)
    original=images(camera)
    assert call("get_app_state")==state
    identities=[]
    for frame,gate in zip(frames,(12,36,24,24)):
        prior=snapshot(ids)
        app=call("get_app_state")
        read=lens(camera,frame,gate)
        args=target(camera,frame,gate)
        result=call("set_camera_lens",error=None,**args)
        after=snapshot(ids)
        actual=lens(camera,frame,gate)
        current=call("get_app_state")
        rejected=bool(result.get("isError"))
        if rejected:
            assert after==prior and current==app and actual==read
        else:
            assert result["requested_focal_length_mm"]==args["focal_length_mm"],(args,result)
            assert strip(result)==actual,(args,result,actual)
            safe_target_change(prior,after,camera,{frame})
            state_isolated(app,current)
        exact=not rejected and not result["changed"] and after==prior and current==app and actual==read
        identities.append(exact)
        print("native raw lens single roundtrip "+json.dumps({"frame":frame,"gate":gate,"before":read["vertical_fov"],
            "after":actual["vertical_fov"],"rejected":rejected,"changed":result.get("changed"),"exact":exact},sort_keys=True),flush=True)
        assert path.read_bytes()==source
    single_after=snapshot(ids)
    single_pixels=images(camera)==original
    single_history=history_sentinel(ids,sentinel,before,single_after,cube,state)
    single_save=save_exact(path,source,"single")
    print("native raw lens single controls "+json.dumps({"exact":identities,"history":single_history,"pixels":single_pixels,"save":single_save}),flush=True)

    camera,other,cube,ids,sentinel,before,path,source,state=setup(base,"batch")
    original=images(camera)
    assert call("get_app_state")==state
    targets=[target(camera,frame,gate) for frame,gate in zip(frames,(12,36,24,24))]
    reads=[lens(camera,frame,gate) for frame,gate in zip(frames,(12,36,24,24))]
    result=call("set_camera_lens_keys",error=None,targets=targets)
    after=snapshot(ids)
    app=call("get_app_state")
    rejected=bool(result.get("isError"))
    if rejected:
        assert after==before and app==state and fovs(camera)==raw_fov
    else:
        assert result["undo_grouped"] and len(result["targets"])==len(targets)
        for row,args in zip(result["targets"],targets):
            actual_read=lens(camera,args["frame"],args["sensor_height_mm"])
            assert row["requested_focal_length_mm"]==args["focal_length_mm"],(args,row)
            assert strip(row)==actual_read,(args,row,actual_read)
        safe_target_change(before,after,camera,set(frames))
        state_isolated(state,app)
    batch_exact=not rejected and result["changed"]==0 and all(not row["changed"] for row in result["targets"]) and after==before and app==state and fovs(camera)==raw_fov and all(strip(row)==read for row,read in zip(result["targets"],reads))
    batch_pixels=images(camera)==original
    assert path.read_bytes()==source
    batch_history=history_sentinel(ids,sentinel,before,after,cube,state)
    batch_save=save_exact(path,source,"batch")
    print("native raw lens batch controls "+json.dumps({"rejected":rejected,"changed":result.get("changed"),"exact":batch_exact,
        "history":batch_history,"pixels":batch_pixels,"save":batch_save}),flush=True)

    camera,other,cube,ids,sentinel,before,path,source,state=setup(base,"mixed")
    original=images(camera,(0,10))
    targets=[target(camera,0),dict(target(camera,10),focal_length_mm=35)]
    result=call("set_camera_lens_keys",targets=targets)
    assert result["undo_grouped"] and len(result["targets"])==2 and result["targets"][1]["changed"] and lens(camera,10)["vertical_fov"]==37.84929
    actual=fovs(camera)
    after=snapshot(ids)
    safe_target_change(before,after,camera,{0,10})
    state_isolated(state,call("get_app_state"))
    assert actual[2:]==raw_fov[2:] and path.read_bytes()==source
    mixed_exact=result["changed"]==1 and [row["changed"] for row in result["targets"]]==[False,True] and actual[0]==raw_fov[0]
    mixed_images=images(camera,(0,10))
    mixed_neutral=all(mixed_images[0,mode]==original[0,mode] for mode in modes)
    assert all(mixed_images[10,mode]!=original[10,mode] for mode in modes)
    call("history_action",action="undo")
    assert snapshot(ids)==before and fovs(camera)==raw_fov and images(camera,(0,10))==original
    call("history_action",action="redo")
    assert snapshot(ids)==after and fovs(camera)==actual and images(camera,(0,10))==mixed_images
    call("set_playback",marker=5,playing=False)
    call("select_timelines",save_ids=[cube])
    assert call("project_action",action="save")["saved"]
    committed=path.read_bytes()
    expected_disk=(disk_fov[0],37.84929,1,170)
    assert disk_values(path,camera)==expected_disk, disk_values(path,camera)
    assert call("project_action",action="open",path=str(path))["loaded"]
    assert fovs(camera)==expected_disk and path.read_bytes()==committed
    assert all(render(camera,10,mode)==mixed_images[10,mode] for mode in modes)
    reopened=call("get_app_state")
    assert not reopened["project_changed"]
    print("native raw lens mixed controls "+json.dumps({"changed":result["changed"],"flags":[row["changed"] for row in result["targets"]],
        "actual":actual,"exact":mixed_exact,"neutral_pixels":mixed_neutral,"real_change":True,"undo_redo":True,"disk_reopen":True}),flush=True)
    release(base)
assert not base.exists()
assert all(identities) and single_history and single_pixels and single_save and batch_exact and batch_history and batch_pixels and batch_save and mixed_exact and mixed_neutral, "native lens read/apply identity changed raw authoring or history"
print("native lens raw single and batch read apply identity, boundaries, history, render and mixed persistence exact",flush=True)
