import argparse
import base64
import json
from pathlib import Path
import shutil
import struct
import time
import urllib.request

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
parser.add_argument("--preset",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0
frames=(0,4,5,6,7,8,9,10,12)


def call(name,/,*,raw=False,**args):
    global rid
    rid+=1
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError",False),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError("native scene not ready")


def authored(sid):
    return [{k:v for k,v in key.items() if k not in ("id","selected")}
            for key in call("get_timeline",save_id=sid)["keyframes"]]


def capture(sid,camera,label):
    images,flags={},{}
    for frame in frames:
        state=call("set_playback",marker=frame,playing=False)
        assert state["timeline_marker"]==frame and state["timeline_repeat_mode"]=="off",state
        row=call("get_timeline",save_id=sid)
        assert row["world_pos"]==[0,0,24],row
        values=row["values"]
        flags[frame]=[bool(values.get("SPAWN",True)),bool(values.get("FREEZE",False)),
                      bool(values.get("CLEAR",False)),bool(values.get("CUSTOM_SEED",False)),values["SEED"]]
        time.sleep(.25)
        image=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
                   renderer="standard",width=192,height=128,samples=2)
        png=base64.b64decode(image["content"][1]["data"],validate=True)
        assert png.startswith(bytes.fromhex("89504e470d0a1a0a"))
        assert struct.unpack(">II",png[16:24])==(192,128)
        (root/f"{label}-{frame}.png").write_bytes(png)
        images[frame]=png
    return images,flags


ready()
source=opts.preset.read_bytes()
preset=root/"rain.miparticles"
shutil.copyfile(opts.preset,preset)
call("project_action",action="new",name="frameskip particle fixture",folder=str(root/"scene"))
call("set_playback",marker=0,tempo=30,playing=False,repeat="off")
imported=call("import_asset_to_scene",path=str(preset))
assert imported["ok"] and imported["created_count"]==1,imported
sid=imported["created_timelines"][0]["save_id"]
settings=call("configure_particles",save_id=sid,spawn_constant=False,spawn_amount=40,
        spawn_region_use=True,spawn_region_type="box",spawn_region_box_size=[40,40,0],
        destroy_at_amount=True,destroy_at_amount_val=100)
assert not settings["spawn_constant"] and settings["spawn_amount"]==40
for frame,spawn,freeze,clear,seed in ((0,False,False,False,1729),(5,True,False,False,5837),
        (7,False,True,False,5837),(9,False,False,True,5837),(12,False,False,False,5837)):
    call("add_keyframe",save_id=sid,frame=frame,values={"POS_X":0,"POS_Y":0,"POS_Z":24,
        "SPAWN":spawn,"FREEZE":freeze,"CLEAR":clear,"CUSTOM_SEED":True,"SEED":seed})
camera=call("create_object",type="camera",name="particle camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-100,24],target=[0,0,24])
assert call("get_timeline",save_id=camera)["world_pos"]==[0,-100,24]
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False)
original=authored(sid)
assert [k["frame"] for k in original]==[0,5,7,9,12]
expected={0:[False,False,False,True,1729],4:[False,False,False,True,1729],
          5:[True,False,False,True,5837],6:[True,False,False,True,5837],
          7:[False,True,False,True,5837],8:[False,True,False,True,5837],
          9:[False,False,True,True,5837],10:[False,False,True,True,5837],
          12:[False,False,False,True,5837]}
plain,flags=capture(sid,camera,"plain")
assert flags==expected,flags
assert plain[0]==plain[4] and plain[5]!=plain[4] and plain[7]!=plain[4], "native seeded burst or freeze not visible"
assert plain[9]==plain[0] and plain[10]==plain[0], "native authored clear not visible"
call("set_playback",marker=0,playing=False)
mod=call("add_modifier",save_id=sid,modifier="frameskip",values={"MODIFIER_FRAMESKIP":True,"MODIFIER_FRAMESKIP_VALUE":4})
assert mod["ok"],mod
assert call("get_timeline",save_id=mod["modifier_save_id"])["values"]["MODIFIER_FRAMESKIP_VALUE"]==4
held,held_flags=capture(sid,camera,"held")
assert authored(sid)==original
print("NATIVE_FRAMESKIP_PARTICLE_FLAGS",json.dumps({"plain":flags,"held":held_flags,
      "matching_png":{f:plain[f]==held[f] for f in frames}},sort_keys=True),flush=True)
assert held_flags==expected,held_flags
assert held==plain,"frameskip changed authored particle events"
saved=call("project_action",action="save")
assert saved["saved"]
path=Path(saved["path"])
saved_bytes=path.read_bytes()
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
reopen,reopen_flags=capture(sid,camera,"reopened")
assert reopen_flags==expected and reopen==plain and authored(sid)==original
assert path.read_bytes()==saved_bytes and opts.preset.read_bytes()==source and preset.read_bytes()==source
print("native frameskip preserves authored off-grid particle burst seed, freeze, clear and reopen",flush=True)
