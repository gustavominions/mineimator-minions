import argparse
import base64
import hashlib
import io
import json
from pathlib import Path
import tempfile
import time
import urllib.request

from PIL import Image

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output", required=True, type=Path)
parser.add_argument("--reference", type=Path)
parser.add_argument("--expect-baseline", action="store_true")
args = parser.parse_args()
assert not (args.expect_baseline and args.reference), "baseline must not use a reference from another run"
assert 1 <= args.disposable_editor <= 65535
args.output.mkdir(parents=True, exist_ok=True)
url = f"http://127.0.0.1:{args.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def rpc(name, /, **values):
    global rid
    rid += 1
    message = {"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":values}}
    request = urllib.request.Request(url,json.dumps(message).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(request,timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError",False), (name,result)
    return result

def call(name, /, **values):
    return json.loads(rpc(name,**values)["content"][0]["text"])

def ready():
    deadline = time.monotonic()+180
    while time.monotonic()<deadline:
        state = call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError(("native idle",state))

def round_aim(camera):
    current = call("get_timeline",save_id=camera)["values"]
    call("set_timeline_values",save_id=camera,values={k:round(current.get(k,0)) for k in ("ROT_X","ROT_Z")})

def frame(camera, pass_name, label):
    result = rpc("render_camera_frame", camera_save_id=camera, renderer="realistic",
                 width=256,height=192,samples=1,frame=0,remove_background=True,
                 render_pass=pass_name,profile=True)
    meta = json.loads(result["content"][0]["text"])
    assert meta["frame"] == 0 and meta["samples"] == 1,meta
    assert meta.get("render_pass","combined") == pass_name,meta
    assert meta["point_shadow_passes"] == meta["point_multiview_passes"] == 0,meta
    png = base64.b64decode(result["content"][1]["data"],validate=True)
    assert png[:8] == bytes.fromhex("89504e470d0a1a0a")
    image = Image.open(io.BytesIO(png)).convert("RGBA")
    assert image.size == (256,192)
    (args.output / (label + "-" + pass_name + ".png")).write_bytes(png)
    return image, hashlib.sha256(png).hexdigest()

ready()
with tempfile.TemporaryDirectory(prefix="minions-shadowless-alpha-") as tmp:
    call("project_action",action="new",name="shadowless alpha fixture",folder=tmp)
    camera = call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-200,0],target=[0,0,0])
    round_aim(camera)
    front = call("create_object",type="cube",name="front",values={
        "POS_Y":-20,"SCA_X":4,"SCA_Y":0.1,"SCA_Z":4,"RGB_MUL":"#D06030","ALPHA":0.4})["save_id"]
    back = call("create_object",type="cube",name="back",values={
        "POS_Y":40,"SCA_X":8,"SCA_Y":0.1,"SCA_Z":8,"RGB_MUL":"#4070D0","ALPHA":1})["save_id"]
    light = call("create_object",type="point_light",name="point",values={
        "POS_X":-35,"POS_Y":-100,"POS_Z":40,"LIGHT_RANGE":220,"LIGHT_STRENGTH":1,
        "LIGHT_FADE_SIZE":1,"LIGHT_SPECULAR_STRENGTH":0,"LIGHT_COLOR":"#FFFFFF"})["save_id"]
    call("set_environment",sky_time=45,twilight=False,sky_clouds_show=False,
         ground_show=False,fog_show=False,sunlight_strength=0,sunlight_color="#000000",
         ambient_color="#202020",brightness=1)
    call("set_playback",marker=0,playing=False)
    saved=call("project_action",action="save")
    assert saved["saved"]
    path=Path(saved["path"])
    original=path.read_text(encoding="utf-8")
    images={}
    hashes={}
    def scene(label, front_hidden, back_hidden, alpha, alpha_mode):
        document=json.loads(original)
        render=document["render"]
        render["graphics"]["render_alpha_mode"]=alpha_mode
        render["graphics"]["render_distance"]=1024
        render["realistic"].update(samples=1,shadows=True,ssao=False,indirect=False,
             reflections=False,glow=False,aa=False,shadows_jittered=False,shadows_transparent=False,subsurface_samples=0)
        for entry in document["timelines"]:
            if entry["id"] == front:
                entry["hide"]=front_hidden
                entry["alpha_mode"]=alpha_mode
            elif entry["id"] == back:
                entry["hide"]=back_hidden
            elif entry["id"] == light:
                entry["shadows"]=False
        path.write_text(json.dumps(document,separators=(",",":")),encoding="utf-8")
        assert call("project_action",action="open",path=str(path))["loaded"]
        ready()
        call("set_timeline_values",save_id=front,values={"ALPHA":alpha})
        call("set_playback",marker=0,playing=False)
        assert call("project_action",action="save")["saved"]
        persisted=json.loads(path.read_bytes())
        assert persisted["render"]["graphics"]["render_alpha_mode"]==alpha_mode
        for k in ("ssao","indirect","reflections","glow","aa","shadows_jittered","shadows_transparent"):
            assert not persisted["render"]["realistic"][k],(k,persisted["render"]["realistic"])
        assert persisted["render"]["realistic"]["shadows"]
        assert persisted["render"]["realistic"]["samples"]==1
        current = {tl["id"]:tl for tl in persisted["timelines"]}
        assert bool(current[front]["hide"])==front_hidden and bool(current[back]["hide"])==back_hidden
        assert current[front]["alpha_mode"]==alpha_mode and not current[light]["shadows"]
        saved_front = current[front]
        default_alpha = saved_front["default_values"].get("ALPHA",1)
        assert default_alpha == 1, saved_front
        saved_values = saved_front["keyframes"]["0"] if saved_front["animated"] else saved_front["current_values"]
        live_values = call("get_timeline",save_id=front)["values"]
        for source in (saved_values,live_values):
            actual_alpha = source.get("ALPHA",default_alpha) if alpha == 1 else source["ALPHA"]
            assert type(actual_alpha) in (int,float) and abs(actual_alpha-alpha)<1e-6,(label,source,alpha)
        state=ready()
        values=[call("get_timeline",save_id=sid) for sid in (front,back,light,camera)]
        images[label]={}
        hashes[label]={}
        for pass_name in ("depth","shadows","combined"):
            image,digest=frame(camera,pass_name,label)
            image2,digest2=frame(camera,pass_name,label+"-repeat")
            assert digest==digest2,(label,pass_name,digest,digest2)
            images[label][pass_name]=image
            hashes[label][pass_name]=digest
            assert call("get_app_state")==state and [call("get_timeline",save_id=sid) for sid in (front,back,light,camera)]==values
    scene("front-opaque",False,True,1,1)
    scene("back-only",True,False,0.4,1)
    scene("both-hashed",False,False,0.4,1)
    scene("both-blend",False,False,0.4,0)

    front_depth=images["front-opaque"]["depth"]
    back_depth=images["back-only"]["depth"]
    both_depth=images["both-hashed"]["depth"]
    front_beauty=images["front-opaque"]["combined"]
    back_beauty=images["back-only"]["combined"]
    def interior(image,x,y):
        return all(image.getpixel((x+dx,y+dy))[3]==255 for dx in (-1,0,1) for dy in (-1,0,1))
    points={"front":[],"back":[]}
    ambiguous=0
    for y in range(1,191):
        for x in range(1,255):
            if not interior(front_beauty,x,y) or not interior(back_beauty,x,y):
                continue
            p=(x,y)
            fd,bd,actual=front_depth.getpixel(p),back_depth.getpixel(p),both_depth.getpixel(p)
            if fd==bd:
                continue
            if actual==fd:
                points["front"].append(p)
            elif actual==bd:
                points["back"].append(p)
            else:
                ambiguous+=1
    assert len(points["front"])>=100 and len(points["back"])>=100,(len(points["front"]),len(points["back"]),ambiguous)
    assert ambiguous==0,("independent depth classification",ambiguous)
    report={"hashes":hashes,"points":{k:len(v) for k,v in points.items()},"mismatch":{}}
    for kind,control in (("front","front-opaque"),("back","back-only")):
        report["mismatch"][kind]={}
        for pass_name in ("shadows","combined"):
            expected=images[control][pass_name]
            actual=images["both-hashed"][pass_name]
            informative=[p for p in points[kind] if images["front-opaque"][pass_name].getpixel(p)!=images["back-only"][pass_name].getpixel(p)]
            assert len(informative)>=100,(kind,pass_name,len(informative))
            wrong=[p for p in informative if expected.getpixel(p)!=actual.getpixel(p)]
            report["mismatch"][kind][pass_name]={"informative":len(informative),"different":len(wrong),
                 "examples":[[p, expected.getpixel(p),actual.getpixel(p)] for p in wrong[:8]]}
    print("SHADOWLESS_ALPHA_ORACLE",json.dumps(report,sort_keys=True),flush=True)
    (args.output/"report.json").write_text(json.dumps(report,indent=2,sort_keys=True),encoding="utf-8")
    if args.reference:
        reference=json.loads(args.reference.read_text(encoding="utf-8"))
        for label in ("front-opaque","back-only","both-blend"):
            assert hashes[label]==reference["hashes"][label], (label,hashes[label],reference["hashes"][label])
        assert hashes["both-hashed"]["depth"]==reference["hashes"]["both-hashed"]["depth"]
        assert report["points"]==reference["points"],(report["points"],reference["points"])
        for side in ("front","back"):
            for pass_name in ("shadows","combined"):
                assert report["mismatch"][side][pass_name]["informative"]==reference["mismatch"][side][pass_name]["informative"],(side,pass_name,report["mismatch"][side][pass_name],reference["mismatch"][side][pass_name])
    if args.expect_baseline:
        assert all(v["different"]==0 for v in report["mismatch"]["front"].values()),report
        assert all(v["different"]>0 for v in report["mismatch"]["back"].values()),report
    else:
        assert all(v["different"]==0 for a in report["mismatch"].values() for v in a.values()),report

if args.expect_baseline:
    print("native shadowless alpha baseline defect reproduced")
else:
    print("native shadowless point light hashed alpha agrees with exact depth-selected foreground and background controls")
