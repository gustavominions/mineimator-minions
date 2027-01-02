import argparse
import base64
import json
from pathlib import Path
import struct
import time
import urllib.request
import zlib

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0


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


def texture(name,value):
    path=root/(name+".png")
    def chunk(tag,data):
        return struct.pack(">I",len(data))+tag+data+struct.pack(">I",zlib.crc32(tag+data)&0xffffffff)
    pixels=(b"\0"+bytes([value])*24)*8
    path.write_bytes(bytes.fromhex("89504e470d0a1a0a")+
        chunk(b"IHDR",struct.pack(">IIBBBBB",8,8,8,2,0,0,0))+
        chunk(b"IDAT",zlib.compress(pixels))+chunk(b"IEND",b""))
    asset=call("import_asset",type="texture",path=str(path))
    assert asset["ready"],asset
    return asset["save_id"]


def authored(sid):
    return [{k:v for k,v in key.items() if k not in ("id","selected")}
            for key in call("get_timeline",save_id=sid)["keyframes"]]


def evaluated(sid,frame):
    call("set_playback",marker=frame,playing=False)
    return call("get_timeline",save_id=sid)["values"]["TEXTURE_OBJ"]


def render(camera,frame,label):
    state=ready()
    result=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,
                renderer="standard",width=256,height=144)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert png.startswith(bytes.fromhex("89504e470d0a1a0a"))
    assert struct.unpack(">II",png[16:24])==(256,144)
    assert call("get_app_state")==state
    (root/f"{label}.png").write_bytes(png)
    return png


ready()
call("project_action",action="new",name="key reference redo",folder=str(root/"scene"))
white=texture("white-mask",255)
black=texture("black-mask",0)
assert white!=black
resources_before={item["save_id"] for item in call("list_resources")["resources"]}
assert {white,black}<=resources_before
call("set_environment",sunlight_strength=0,sunlight_color="#000000",ambient_color="#000000",
     sky_color="#101010",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,brightness=1)
receiver=call("create_object",type="cube",name="receiver",values={"POS_X":0,"POS_Y":0,"POS_Z":0,
              "SCA_X":6,"SCA_Y":.25,"SCA_Z":6,"RGB_MUL":"#808080","ROUGHNESS":1})["save_id"]
pivot=call("set_rotation_pivot",save_id=receiver,position=[0,0,0],enabled=True)
assert pivot["enabled"] and pivot["effective_position"]==[0,0,0]
camera=call("create_object",type="camera",name="receiver camera",values={"CAM_FOV":60})["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-180,0],target=[0,0,0])
assert call("get_timeline",save_id=camera)["world_pos"]==[0,-180,0]
light=call("create_object",type="spot_light",name="projector",values={"POS_X":0,"POS_Y":-80,"POS_Z":0,
           "ROT_X":0,"ROT_Y":0,"ROT_Z":0,"LIGHT_RANGE":200,"LIGHT_STRENGTH":3,
           "LIGHT_COLOR":"#FFFFFF","LIGHT_SIZE":0,"LIGHT_VOLUME_STRENGTH":0,
           "LIGHT_SPOT_RADIUS":60,"LIGHT_SPOT_SHARPNESS":.75})["save_id"]
call("set_light_shadows",targets=[{"save_id":light,"shadows":False}])
for frame,res in ((0,white),(10,black)):
    call("add_keyframe",save_id=light,frame=frame)
    call("configure_light_gobo",save_id=light,frame=frame,texture_save_id=res,offset=[0,0],repeat=[1,1])
    assert call("configure_light_gobo",save_id=light,frame=frame)["texture_save_id"]==res
plain=authored(light)
assert [key["frame"] for key in plain]==[0,10]
assert [evaluated(light,f) for f in (0,10)]==[white,black]
control=render(camera,0,"white-control")
dark=render(camera,10,"black-control")
assert control!=dark,"native reference textures did not affect rendered receiver"
captured=evaluated(light,4)
assert captured in (white,black)
opposite=10 if captured==white else 0
expected_png=render(camera,4,"original-reference")
assert expected_png==(control if captured==white else dark)
created=call("add_keyframe",save_id=light,frame=4)
assert created["frame"]==4 and created["save_id"]==light,created
assert call("configure_light_gobo",save_id=light,frame=4)["texture_save_id"]==captured
original=authored(light)
assert [key["frame"] for key in original]==[0,4,10] and [original[0],original[2]]==plain
assert render(camera,4,"captured-reference")==expected_png
call("history_action",action="undo")
assert authored(light)==plain
assert evaluated(light,opposite)!=captured
call("select_timelines",save_ids=[receiver])
call("history_action",action="redo")
state=call("get_app_state")
assert state["timeline_marker"]==opposite and state["selected_save_ids"]==[receiver],state
actual=authored(light)
assert actual==original,(actual,original)
assert call("configure_light_gobo",save_id=light,frame=4)["texture_save_id"]==captured
assert evaluated(light,4)==captured
assert render(camera,4,"reference-redone")==expected_png
assert {item["save_id"] for item in call("list_resources")["resources"]}==resources_before
saved=call("project_action",action="save")
assert saved["saved"]
path=Path(saved["path"])
source=path.read_bytes()
assert call("project_action",action="open",path=str(path))["loaded"]
ready()
assert authored(light)==original
assert call("configure_light_gobo",save_id=light,frame=4)["texture_save_id"]==captured
assert evaluated(light,4)==captured and render(camera,4,"reference-reopened")==expected_png
assert path.read_bytes()==source and not call("get_app_state")["project_changed"]
assert {white,black}<={item["save_id"] for item in call("list_resources")["resources"]}
print("native key creation redo preserves exact gobo resource identity and rendered reference after reopen",flush=True)
