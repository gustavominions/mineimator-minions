import argparse
import base64
import hashlib
import json
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native explicit camera motion blur baseline")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=False)
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
width, height = 192, 128
rid = 0
modes = ("standard", "realistic")
frame = 10


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                       "params":{"name":name,"arguments":args}}).encode()
    request = urllib.request.Request(url,data,headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request,timeout=180) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def decode(data):
    assert data.startswith(bytes.fromhex("89504e470d0a1a0a"))
    offset = 8
    payload = bytearray()
    while offset < len(data):
        n, kind = struct.unpack(">I4s", data[offset:offset+8])
        chunk = data[offset+8:offset+8+n]
        assert zlib.crc32(kind+chunk) & 0xffffffff == int.from_bytes(data[offset+8+n:offset+12+n],"big")
        offset += n+12
        if kind == b"IHDR":
            w,h,depth,color,compression,filtering,interlace=struct.unpack(">IIBBBBB",chunk)
            assert (w,h,depth,compression,filtering,interlace)==(width,height,8,0,0,0) and color in (2,6)
        elif kind==b"IDAT":
            payload.extend(chunk)
        elif kind==b"IEND":
            break
    c=4 if color==6 else 3
    stride=width*c
    raw=zlib.decompress(payload)
    assert len(raw)==height*(stride+1)
    prev=bytearray(stride)
    rgb=bytearray()
    for y in range(height):
        method=raw[y*(stride+1)]
        assert method<=4
        row=bytearray(raw[y*(stride+1)+1:(y+1)*(stride+1)])
        for x in range(stride):
            if method==0:
                break
            a=row[x-c] if x>=c else 0
            b=prev[x]
            d=prev[x-c] if x>=c else 0
            if method==1:
                value=a
            elif method==2:
                value=b
            elif method==3:
                value=(a+b)//2
            else:
                p=a+b-d
                pa,pb,pd=abs(p-a),abs(p-b),abs(p-d)
                value=a if pa<=pb and pa<=pd else b if pb<=pd else d
            row[x]=(row[x]+value)&255
        if c==4:
            assert all(x==255 for x in row[3::4]), ("nonopaque beauty",y)
            for x in range(0,stride,4):
                rgb.extend(row[x:x+3])
        else:
            rgb.extend(row)
        prev=row
    assert len(rgb)==width*height*3
    assert len(set(zip(rgb[::3],rgb[1::3],rgb[2::3])))>16, "constant or nearly constant beauty"
    return bytes(rgb)



def digest(data):
    return hashlib.sha256(data).hexdigest()


def changed(a,b):
    assert len(a)==len(b)==width*height*3
    return sum(a[i:i+3]!=b[i:i+3] for i in range(0,len(a),3))


def snapshot():
    app = call("get_app_state")
    assert app["timeline_marker"]==frame and not app["timeline_playing"] and not app["project_changed"], app
    assert app["selected_save_ids"]==[subject], app
    return app, call("list_timelines"), {sid:call("get_timeline",save_id=sid) for sid in (a,b,fx,bfx)}, Path(app["project_file"]).read_bytes()


def preview(camera,mode,label):
    before = snapshot()
    args = {"frame":frame,"renderer":mode,"width":width,"height":height}
    if camera is not None:
        args["camera_save_id"] = camera
    if mode=="realistic":
        args["samples"]=8
    result = call("render_camera_frame",raw=True,**args)
    meta = json.loads(result["content"][0]["text"])
    expected = camera if camera is not None else before[0]["active_camera_save_id"]
    assert meta["camera_save_id"]==expected and meta["frame"]==frame and (meta["width"],meta["height"])==(width,height), meta
    blob = base64.b64decode(result["content"][1]["data"],validate=True)
    assert meta["bytes"]==len(blob), meta
    pixels = decode(blob)
    (root/f"{label}-{mode}.png").write_bytes(blob)
    assert snapshot()==before, ("preview changed authored or editor state",label,mode)
    return pixels


def export(camera,mode,label):
    before = snapshot()
    output = root/f"{label}-{mode}-sequence"
    args = {"camera_save_id":camera,"output_directory":str(output),"renderer":mode,
            "start_frame":frame,"end_frame":frame+1,"width":width,"height":height,"fps":30}
    if mode=="realistic":
        args["samples"]=8
    start=call("export_image_sequence",**args)
    assert start["job_id"],start
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        status=call("get_export_status",job_id=start["job_id"])
        if status["state"] not in ("starting","running"):
            break
        time.sleep(.1)
    else:
        raise AssertionError(("sequence timeout",label,mode))
    assert status["state"]=="succeeded" and status["camera_save_id"]==camera, status
    plan=status["plan"]
    assert (plan["start_frame"],plan["end_frame"],plan["project_tempo"],plan["fps"],plan["width"],plan["height"],plan["renderer"])==(frame,frame+1,30,30,width,height,mode),status
    if mode=="realistic":
        assert status["samples_override"]==status["last_frame_samples"]==status["completed_samples"]==8,status
    print(f"native pinned movie {label} {mode}: active={before[0]['active_camera_save_id']} pinned={status['camera_save_id']} plan={plan} progress={status['progress']}",flush=True)
    files=list(output.glob("*.png"))
    assert len(files)==1,files
    pixels=decode(files[0].read_bytes())
    after=snapshot()
    assert after[0]["export"]==status and before[0]["export"]!=status,("unexpected export status",before[0]["export"],after[0]["export"],status)
    assert status["terminal"] and status["success"] and status["frames_done"]==status["total_frames"]==1,status
    old_app=dict(before[0])
    new_app=dict(after[0])
    old_app.pop("export")
    new_app.pop("export")
    expected=(old_app,*before[1:])
    actual=(new_app,*after[1:])
    if expected!=actual:
        def diff(old,new,path):
            if old==new:
                return []
            if isinstance(old,dict) and isinstance(new,dict):
                return [entry for key in sorted(old.keys()|new.keys()) for entry in diff(old.get(key),new.get(key),f"{path}/{key}")]
            if isinstance(old,(tuple,list)) and isinstance(new,(tuple,list)) and len(old)==len(new):
                return [entry for i,(x,y) in enumerate(zip(old,new)) for entry in diff(x,y,f"{path}/{i}")]
            if isinstance(old,bytes) and isinstance(new,bytes):
                return [(path,{"bytes":len(old),"sha256":digest(old)},{"bytes":len(new),"sha256":digest(new)})]
            return [(path,old,new)]
        print("native pinned movie unexpected state diff "+json.dumps(diff(expected,actual,"snapshot"),sort_keys=True),flush=True)
    assert expected==actual, ("pinned movie changed authored or editor state",label,mode)
    return pixels


def strength(effect,n):
    field="CAM_FX_MOTION_BLUR_STRENGTH"
    call("set_timeline_values",save_id=effect,frame=0,values={field:n})
    call("set_playback",marker=frame,playing=False)
    initial=call("get_timeline",save_id=effect)
    print(f"native motion blur strength request={n} before constant keys: evaluated={initial['values'].get(field)} "
          f"keys={[(k['frame'],k['values'].get(field)) for k in initial['keyframes']]}",flush=True)
    assert initial["animated"] and any(k["frame"]==0 for k in initial["keyframes"]),initial
    # The fixture requires constant shutter strength, not a keyframed ramp.
    for at in sorted({k["frame"] for k in initial["keyframes"]} | {0,10,20}):
        if at!=0:
            call("set_timeline_values",save_id=effect,frame=at,values={field:n})
    call("set_playback",marker=frame,playing=False)
    actual=call("get_timeline",save_id=effect)
    values=[(k["frame"],k["values"].get(field)) for k in actual["keyframes"]]
    print(f"native motion blur constant strength request={n} evaluated={actual['values'].get(field)} keys={values}",flush=True)
    assert actual["values"].get(field)==n and all(value==n for _,value in values),(n,actual)


def settle(camera):
    call("select_timelines",save_ids=[subject])
    call("set_playback",marker=frame,playing=False)
    actual=call("get_app_state")
    assert actual["active_camera_save_id"]==camera,actual
    assert call("project_action",action="save")["saved"]


def activate(camera):
    for at in (0,10,20):
        result=call("set_camera_cut",camera_save_id=camera,frame=at)
        assert result["authored_camera_save_id"]==camera and result["visible_camera_save_ids"]==[camera],result
    settle(camera)


def keys_without_visibility(sid):
    info=call("get_timeline",save_id=sid)
    rows=[]
    for key in info["keyframes"]:
        values=dict(key["values"])
        values.pop("VISIBLE",None)
        rows.append((key["id"],key["frame"],values,key["curve"]))
    return rows


assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="explicit-motion-blur",folder=str(root/"project"))
call("set_playback",tempo=30,marker=0,playing=False)
b=call("create_object",type="camera",name="static camera",values={"POS_X":-68,"POS_Y":20,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":90,"CAM_FOV":50})["save_id"]
a=call("create_object",type="camera",name="moving camera",values={"POS_X":-80,"POS_Y":-64,"POS_Z":8,"ROT_X":0,"ROT_Y":0,"ROT_Z":90,"CAM_FOV":45})["save_id"]
subject=call("create_object",type="cube",name="orange subject",values={"POS_Z":8,"RGB_MUL":"#fb6020"})["save_id"]
call("create_object",type="cube",name="green reference",values={"POS_Y":22,"POS_Z":8,"RGB_MUL":"#1cde70"})
call("create_object",type="cube",name="blue reference",values={"POS_X":12,"POS_Y":-22,"POS_Z":18,"RGB_MUL":"#4080ef"})
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#b0b0b0",sky_color="#151826")
for at,y in ((0,-64),(10,0),(20,64)):
    call("set_timeline_values",save_id=a,frame=at,values={"POS_Y":y,"VISIBLE":True})
    call("set_keyframe_curve",save_id=a,frame=at,transition="linear")
    call("set_timeline_values",save_id=b,frame=at,values={"POS_Y":20,"VISIBLE":False})
    call("set_keyframe_curve",save_id=b,frame=at,transition="linear")
fx=call("add_camera_effect",camera_save_id=a,effect="motion_blur",values={"CAM_FX_MOTION_BLUR_STRENGTH":0})["effect_save_id"]
bfx=call("add_camera_effect",camera_save_id=b,effect="motion_blur",values={"CAM_FX_MOTION_BLUR_STRENGTH":0})["effect_save_id"]
strength(fx,0)
strength(bfx,0)
activate(a)
a_keys,b_keys=keys_without_visibility(a),keys_without_visibility(b)
assert call("get_timeline",save_id=a)["world_pos"]==[-80,0,8]
sharp_active={m:preview(a,m,"active-sharp") for m in modes}
assert {m:preview(None,m,"implicit-active-sharp") for m in modes}==sharp_active
pin_active_sharp={m:export(a,m,"active-pin-sharp") for m in modes}
strength(fx,5)
settle(a)
actual_fx=call("get_timeline",save_id=fx)
assert actual_fx["values"]["CAM_FX_MOTION_BLUR_STRENGTH"]==5,actual_fx
fx_active_keys=keys_without_visibility(fx)
fx_active_flags={k:actual_fx.get(k) for k in ("hide","lock","renderer_visibility","values")}
blur_active={m:preview(a,m,"active-blur") for m in modes}
assert {m:preview(None,m,"implicit-active-blur") for m in modes}==blur_active
assert {m:preview(a,m,"active-blur-repeat") for m in modes}==blur_active
pin_active={m:export(a,m,"active-pin-blur") for m in modes}
failures=[]
def gate(ok,label,detail):
    if not ok:
        failures.append((label,detail))
for m in modes:
    gate(changed(sharp_active[m],blur_active[m])>64,"active blur absent",m)
activate(b)
assert (keys_without_visibility(a),keys_without_visibility(b))==(a_keys,b_keys)
assert call("get_timeline",save_id=a)["world_pos"]==[-80,0,8]
blur_inactive={m:preview(a,m,"inactive-blur") for m in modes}
assert {m:preview(a,m,"inactive-blur-repeat") for m in modes}==blur_inactive
pin_inactive={m:export(a,m,"inactive-pin-blur") for m in modes}
for m in modes:
    print(f"native exclusive inactive pinned delta {m}: {changed(pin_active[m],pin_inactive[m])} "
          f"active={digest(pin_active[m])} inactive={digest(pin_inactive[m])}",flush=True)
strength(fx,0)
settle(b)
sharp_inactive={m:preview(a,m,"inactive-sharp") for m in modes}
pin_sharp={m:export(a,m,"inactive-pin-sharp") for m in modes}
for m in modes:
    delta=changed(sharp_active[m],blur_active[m])
    lost=changed(sharp_inactive[m],blur_inactive[m])
    pinned=changed(pin_sharp[m],pin_inactive[m])
    pin_positive=changed(pin_active_sharp[m],pin_active[m])
    print(f"native exclusive inactive comparison {m}: active={delta} inactive={lost} pinned={pinned} pin_active={pin_positive} "
          f"sharp_delta={changed(sharp_active[m],sharp_inactive[m])} pin_sharp_delta={changed(pin_active_sharp[m],pin_sharp[m])} "
          f"sharp={digest(sharp_active[m])} inactive_sharp={digest(sharp_inactive[m])} active_blur={digest(blur_active[m])} inactive_blur={digest(blur_inactive[m])} "
          f"pin_active_sharp={digest(pin_active_sharp[m])} pin_inactive_sharp={digest(pin_sharp[m])}",flush=True)
    gate(sharp_inactive[m]==sharp_active[m],"sharp chosen camera changed with authored active camera",m)
    gate(blur_inactive[m]==sharp_inactive[m] and pin_inactive[m]==pin_sharp[m]==pin_active_sharp[m],
         "exclusive hidden camera behavior changed",m)
    gate(pin_positive>64,"active pinned blur absent",(m,pin_positive))
    old={
        "standard":("8d10c4e25c9fa3ff21f3f940a1505ae6c2212a0bc1dd06db1c62870864c7d5f9",
                    "966166edb0ffbd9c39ea24dc1d37566c892487202a84af33fab30143db2babfe"),
        "realistic":("f160afe11ee159f0925d48b129719656f9d5737ef6207a588817bde2c6789957",
                     "5e35ac33cd49aaafaf9e8cab2d03431fdd3c66ea39bfe7b2edf6fab9571b724e")
    }[m]
    gate((digest(sharp_active[m]),digest(blur_active[m]))==old and pin_active[m]==blur_active[m],
         "prior actual active or pinned visual output changed",m)
for at in (0,10,20):
    call("set_timeline_values",save_id=a,frame=at,values={"VISIBLE":True})
    both=call("get_camera_cut",frame=at)
    assert set(both["visible_camera_save_ids"])=={a,b},both
settle(b)
assert (keys_without_visibility(a),keys_without_visibility(b))==(a_keys,b_keys)
both_sharp={m:preview(a,m,"both-visible-sharp") for m in modes}
both_pin_sharp={m:export(a,m,"both-visible-pin-sharp") for m in modes}
strength(fx,5)
settle(b)
assert call("get_timeline",save_id=a)["world_pos"]==[-80,0,8]
fx_both=call("get_timeline",save_id=fx)
assert keys_without_visibility(fx)==fx_active_keys and {k:fx_both.get(k) for k in fx_active_flags}==fx_active_flags,(fx_both,fx_active_flags)
both_blur={m:preview(a,m,"both-visible-blur") for m in modes}
assert {m:preview(a,m,"both-visible-blur-repeat") for m in modes}==both_blur
both_pin_blur={m:export(a,m,"both-visible-pin-blur") for m in modes}
for m in modes:
    preview_delta=changed(both_sharp[m],both_blur[m])
    pin_delta=changed(both_pin_sharp[m],both_pin_blur[m])
    print(f"native visible inactive comparison {m}: preview_delta={preview_delta} pinned_delta={pin_delta} "
          f"sharp_delta={changed(sharp_active[m],both_sharp[m])} pin_active_delta={changed(pin_active[m],both_pin_blur[m])} "
          f"pin_sharp_delta={changed(pin_active_sharp[m],both_pin_sharp[m])} sharp={digest(both_sharp[m])} "
          f"blur={digest(both_blur[m])} pin_blur={digest(both_pin_blur[m])} pin_sharp={digest(both_pin_sharp[m])}",flush=True)
    gate(both_sharp[m]==sharp_active[m],"visible inactive sharp changed",m)
    gate(both_pin_sharp[m]==pin_active_sharp[m] and both_pin_blur[m]==pin_active[m] and pin_delta>64,
         "visible inactive pin lost blur",(m,pin_delta))
    gate(both_blur[m]==blur_active[m]==both_pin_blur[m] and preview_delta==pin_delta and preview_delta>64,
         "visible inactive explicit preview differs from active/pinned blur",(m,preview_delta,pin_delta))
strength(fx,0)
call("set_camera_cut",camera_save_id=b,frame=0)
for at in (10,20):
    call("set_camera_cut",camera_save_id=a,frame=at)
settle(a)
cross_sharp={m:preview(None,m,"authored-cut-sharp") for m in modes}
assert cross_sharp==sharp_active
strength(fx,5)
settle(a)
cross_blur={m:preview(None,m,"authored-cut-blur") for m in modes}
assert {m:preview(a,m,"authored-cut-explicit") for m in modes}==cross_blur
assert cross_blur["standard"]==cross_sharp["standard"],"implicit active Standard blurred across authored camera cut"
assert cross_blur["realistic"]!=blur_active["realistic"],"implicit active Realistic blended across authored camera cut"
print("native implicit active authored cut standard="+str(changed(cross_sharp["standard"],cross_blur["standard"]))+
      " realistic="+str(changed(cross_sharp["realistic"],cross_blur["realistic"])),flush=True)
native_project=Path(call("get_app_state")["project_file"])
(root/"direct-still.miproject").write_bytes(native_project.read_bytes())
strength(fx,0)
activate(b)
b_sharp={m:preview(None,m,"static-active-sharp") for m in modes}
assert {m:preview(b,m,"explicit-static-sharp") for m in modes}==b_sharp
assert all(changed(b_sharp[m],sharp_active[m])>64 for m in modes)
strength(bfx,5)
settle(b)
assert {m:preview(None,m,"static-active-blur") for m in modes}==b_sharp
strength(bfx,0)
call("set_keyframe_curve",save_id=a,frame=0,transition="instant")
call("set_timeline_values",save_id=a,frame=20,values={"POS_Y":0})
activate(a)
assert call("get_timeline",save_id=a)["world_pos"]==[-80,0,8]
cut_sharp={m:preview(None,m,"own-cut-sharp") for m in modes}
strength(fx,5)
settle(a)
cut_blur={m:preview(None,m,"own-cut-blur") for m in modes}
assert cut_blur==cut_sharp,"instant camera transform cut blended distinct poses"
assert {
    m:preview(a,m,"own-cut-explicit-blur") for m in modes
}==cut_blur
assert call("project_action",action="open",path=call("get_app_state")["project_file"])["loaded"]
settle(a)
assert {m:preview(None,m,"own-cut-reopened") for m in modes}==cut_blur
print("native motion blur controls completed; aggregate failures="+json.dumps(failures),flush=True)
assert not failures,failures
print("native visible inactive camera matches active and pinned motion blur; static and authored cuts exact",flush=True)
