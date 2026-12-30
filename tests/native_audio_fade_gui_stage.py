import argparse
import json
import math
from pathlib import Path
import random
import struct
import time
import urllib.request
import wave

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",type=int)
parser.add_argument("--fixture-directory",required=True,type=Path)
parser.add_argument("--verify",action="store_true")
args=parser.parse_args()
root=args.fixture_directory
rid=0
rate=44100
tempo=20
samples=22050
clip=3
pitch=1.5
trim=.05
tail=.2
volume=.5
duration=samples/rate/pitch+tail-trim
rng=random.Random(7731)
pcm=[(rng.randrange(-14000,14001),rng.randrange(-13000,13001)) for _ in range(samples)]

def call(name,/,**arguments):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":arguments}}).encode()
    req=urllib.request.Request(f"http://127.0.0.1:{args.disposable_editor}/mcp",data,
        {"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=120) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,arguments,result)
    return json.loads(result["content"][0]["text"])

def ready(filename):
    deadline=time.monotonic()+90
    while time.monotonic()<deadline:
        app=call("get_app_state")
        rows=[r for r in call("list_resources")["resources"] if r["filename"]==filename]
        if app["assets_ready"] and not app["window_state"] and len(rows)==1 and rows[0]["ready"]: return rows[0]["save_id"]
        time.sleep(.15)
    raise AssertionError(("sound not ready",filename,rows,app))

def f32(x): return struct.unpack("<f",struct.pack("<f",x))[0]

def shape(t,curve):
    t=max(0.,min(1.,t))
    if curve==0: return t
    if curve==1: return math.sin(t*1.5707963267948966)
    return t*t*(3-2*t)

def verify(label,start,fadein,fadeout,curve):
    path=root/("audio-fade-"+label+".mp4")
    assert path.is_file() and path.stat().st_size>0
    raw=(root/(path.name+".f32")).read_bytes()
    assert raw and len(raw)%8==0
    points=list(struct.iter_unpack("<ff",raw))
    first=round(max(0,clip-start)/tempo*rate)
    progress=round((trim+max(0,start-clip)/tempo)*rate)
    last=first+math.ceil(samples/pitch+round(tail*rate)-progress)
    error=0.
    count=0
    for i,actual in enumerate(points):
        expect=(0.,0.)
        if first<=i<last:
            local=start/tempo+i/rate-clip/tempo
            gain=1.
            if fadein>0 and local<fadein: gain*=shape(local/fadein,curve)
            if fadeout>0 and duration-local<fadeout: gain*=shape((duration-local)/fadeout,curve)
            gain=max(0.,min(1.,gain))
            index=int((progress+i-first)*pitch)%samples
            g=f32(f32(volume)*f32(gain))
            expect=tuple(f32(f32(v/32767)*g) for v in pcm[index])
            count+=1
        error=max(error,*(abs(a-b) for a,b in zip(actual,expect)))
        if curve==0 or (fadein==0 and fadeout==0): assert actual==expect,(label,i,actual,expect)
    assert count>10000 and error<2e-7,(label,count,error)
    if start==5: assert any(abs(x)>.02 for pair in points[32:256] for x in pair)
    print("native GUI audio fade raw reference",label,count,error,flush=True)
    return raw

if args.verify:
    a=verify("neutral",0,0,0,1)
    b=verify("zero",0,0,0,2)
    assert a==b
    for curve in (0,1,2):
        verify("curve-"+str(curve),0,.2,.15,curve)
        verify("partial-"+str(curve),5,.2,.15,curve)
    old=json.loads((root/"original44.json").read_bytes())
    active=json.loads((root/"active45.json").read_bytes())
    neutral=json.loads((root/"neutral44.json").read_bytes())
    assert (old["format"],active["format"],neutral["format"])==(44,45,44)
    for field in ("animation_layers","pose_library"):
        assert old[field]==active[field]==neutral[field],field
    assert old["animation_layers"]["version"]==3
    def record(doc,name):
        return next(t for t in doc["timelines"] if t["name"]==name)
    assert record(old,"disk fixture")["area_disk"]==record(active,"disk fixture")["area_disk"]==record(neutral,"disk fixture")["area_disk"]==True
    for field in ("material_graph","keyframes"):
        assert record(old,"layer source")[field]==record(active,"layer source")[field]==record(neutral,"layer source")[field],field
    curve_keys=record(old,"curve fixture")["keyframes"]
    assert curve_keys["0"]["CHANNEL_CURVES"]
    assert curve_keys==record(active,"curve fixture")["keyframes"]==record(neutral,"curve fixture")["keyframes"]
    assert all("CHANNEL_CURVES" not in key for key in record(old,"layer source")["keyframes"].values())
    fade=("audio_fade_in","audio_fade_out","audio_fade_curve")
    assert tuple(record(active,"fade track")[key] for key in fade)==(.2,.15,0)
    assert not any(key in record(old,"fade track") or key in record(neutral,"fade track") for key in fade)
    print("native GUI fade raw PCM neutral exact, all curves/subranges, format44 layer/pose/curve/disk/material coexistence passed",flush=True)
else:
    assert args.disposable_editor
    root.mkdir(parents=True,exist_ok=False)
    file=root/"noise.wav"
    with wave.open(str(file),"wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(rate)
        out.writeframes(b"".join(struct.pack("<hh",*pair) for pair in pcm))
    call("project_action",action="new",name="audio-fade",folder=str(root/"project"))
    call("set_playback",tempo=20,playing=False)
    resource=call("import_asset",path=str(file),type="sound")
    sound=ready(resource["filename"])
    camera=call("create_object",type="camera",name="fade camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-180,50],target=[0,0,20])
    track=call("create_object",type="audio_track",name="fade track")["save_id"]
    call("add_keyframe",save_id=track,frame=3,values={"sound_obj":sound,"sound_pitch":pitch,
        "sound_volume":volume,"sound_start":trim,"sound_end":tail})
    source=call("create_object",type="cube",name="layer source")["save_id"]
    target=call("create_object",type="cube",name="layer target",values={"POS_Y":20})["save_id"]
    for frame,pos in ((0,0),(10,20),(30,40)):
        call("add_keyframe",save_id=source,frame=frame,values={"POS_X":pos,"TRANSITION":"linear"})
    clip=call("create_animation_layer_clip",save_id=source,name="fade compatibility",start_frame=0,end_frame=10)
    assert clip["keyframes"]==2,clip
    call("set_animation_layer",save_id=target,clip_id=clip["clip_id"],start_frame=0,weight=.5,mask=7,fade_in=.1,fade_out=.1)
    curve=call("create_object",type="cube",name="curve fixture",values={"POS_Y":35})["save_id"]
    for frame,pos in ((0,0),(10,20)):
        call("add_keyframe",save_id=curve,frame=frame,values={"POS_X":pos,"TRANSITION":"linear"})
    call("set_keyframe_channel_curve",save_id=curve,frame=0,channel="POS_X",ease_in=[.2,.1],ease_out=[.8,.1])
    graph={"version":1,"nodes":[{"id":1,"op":"color","value":[.25,.5,.75]},
           {"id":2,"op":"scalar","value":.2},{"id":3,"op":"scalar","value":.4},{"id":4,"op":"scalar","value":.1}],
           "outputs":{"tint":1,"roughness":2,"metallic":3,"emissive":4}}
    call("set_shader_graph",save_id=source,graph=graph)
    rig=call("create_object",type="character",name="pose fixture")["save_id"]
    call("pose_library",action="capture",save_id=rig,name="compatibility pose")
    disk=call("create_object",type="area_light",name="disk fixture")["save_id"]
    call("set_playback",marker=0,playing=False)
    path=Path(call("project_action",action="save")["path"])
    doc=json.loads(path.read_bytes())
    assert doc["format"]==44 and doc["animation_layers"]["version"]==3 and doc["pose_library"],doc.keys()
    next(t for t in doc["timelines"] if t["id"]==disk)["area_disk"]=True
    path.write_bytes(json.dumps(doc).encode())
    assert call("project_action",action="open",path=str(path))["loaded"]
    assert ready(resource["filename"])==sound
    assert call("project_action",action="save")["saved"]
    saved=json.loads(path.read_bytes())
    assert saved["format"]==44 and saved["animation_layers"]["version"]==3
    assert next(t for t in saved["timelines"] if t["id"]==curve)["keyframes"]["0"]["CHANNEL_CURVES"]
    assert next(t for t in saved["timelines"] if t["id"]==disk)["area_disk"]==True
    (root/"original44.json").write_bytes(path.read_bytes())
    print("native GUI audio fade format44 coexistence fixture authored",flush=True)
