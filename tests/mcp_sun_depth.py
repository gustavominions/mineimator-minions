import argparse
import base64
import copy
import hashlib
import io
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

from PIL import Image

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--baseline",action="store_true")
parser.add_argument("--reference",type=Path)
parser.add_argument("--report",required=True,type=Path)
opts = parser.parse_args()
assert opts.baseline != bool(opts.reference)
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, raw=False, **args):
    global rid
    rid += 1
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, body, headers={"Content-Type": "application/json",
                                                      "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, result)
    return result if raw else json.loads(result["content"][0]["text"])

def ready():
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        state=call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError("native scene not ready")


WIDTH,HEIGHT=256,192
def source(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))

def rows(doc):
    return {row["id"]:row for row in doc["timelines"]}

def save_variant(document,path,caster,shadows):
    variant=copy.deepcopy(document)
    rows(variant)[caster]["shadows"]=shadows
    compare=copy.deepcopy(variant)
    if "shadows" in rows(document)[caster]:
        rows(compare)[caster]["shadows"]=rows(document)[caster]["shadows"]
    else:
        del rows(compare)[caster]["shadows"]
    assert compare==document
    path.write_text(json.dumps(variant,ensure_ascii=False,separators=(",",":")),encoding="utf-8")
    assert source(path)==variant

def render(cam,renderer,pass_name,name):
    before=ready()
    args=dict(camera_save_id=cam,renderer=renderer,render_pass=pass_name,frame=0,width=WIDTH,height=HEIGHT)
    if renderer=="realistic":
        args["samples"]=2
    result=call("render_camera_frame",raw=True,**args)
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert png[:8]==bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II",png[16:24])==(WIDTH,HEIGHT)
    assert call("get_app_state")==before
    evidence=opts.report.parent/"sun-depth-png"
    evidence.mkdir(exist_ok=True)
    (evidence/(name+".png")).write_bytes(png)
    return png

def digest(png):
    return hashlib.sha256(png).hexdigest()

def changed(a,b):
    with Image.open(io.BytesIO(a)) as aa, Image.open(io.BytesIO(b)) as bb:
        first=aa.convert("RGBA")
        second=bb.convert("RGBA")
        assert first.size==second.size==(WIDTH,HEIGHT)
        return sum(x!=y for x,y in zip(first.getdata(),second.getdata()))

assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-sun-depth-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",folder=str(root/"project"),name="sun-depth")
    for renderer in ("standard","realistic"):
        call("set_render_settings",preset="performance.mirender",renderer=renderer)
    call("set_environment",sunlight_strength=1,sunlight_specular_strength=0,sunlight_color="#FFFFFF",
         ambient_color="#404040",sky_color="#101010",sky_time=35,sky_rotation=90,twilight=False,
         ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,wind_strength=0,
         godray_show=False,brightness=1)
    camera=call("create_object",type="camera",name="vertical shaft camera",values={"CAM_FOV":20})["save_id"]
    receiver=call("create_object",type="cube",name="receiver",values={
        "POS_Z":-1600,"SCA_X":20,"SCA_Y":20,"SCA_Z":1,"RGB_MUL":"#B0B0B0"})["save_id"]
    caster=call("create_object",type="cube",name="caster",values={
        "POS_X":-30,"POS_Z":-1450,"SCA_X":5,"SCA_Y":5,"SCA_Z":5,"RGB_MUL":"#C0C0C0"})["save_id"]
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[])
    call("camera_look_at",save_id=camera,pos=[0,-240,0],target=[0,0,-1600])
    value=call("get_timeline",save_id=camera)["values"]
    rotation={axis:round(value.get(axis,0)) for axis in ("ROT_X","ROT_Z")}
    call("set_timeline_values",save_id=camera,values=rotation)
    def save():
        result=call("project_action",action="save")
        assert result["saved"],result
        file=Path(result["path"])
        doc=source(file)
        for renderer in ("standard","realistic"):
            assert doc["render"][renderer]["shadows"] and doc["render"][renderer]["shadows_sun_cascades"]==2
        return file,doc
    path,deep=save()
    assert rows(deep)[caster].get("shadows",True)
    call("set_timeline_values",save_id=camera,values={"POS_Z":2000})
    call("set_timeline_values",save_id=receiver,values={"POS_Z":400})
    call("set_timeline_values",save_id=caster,values={"POS_Z":550})
    _,raised=save()
    behind=call("create_object",type="cube",name="behind camera control",values={
        "POS_Z":6000,"SCA_X":2,"SCA_Y":2,"SCA_Z":2,"RGB_MUL":"#40A0C0"})["save_id"]
    _,raised_behind=save()
    rows(raised_behind)[behind]["shadows"]=False
    check=copy.deepcopy(raised_behind)
    del check["timelines"][[row["id"] for row in check["timelines"]].index(behind)]
    assert all(rows(check)[sid]==rows(raised)[sid] for sid in rows(raised))
    cases={}
    for height,document in (("deep",deep),("raised",raised)):
        for mode in ("on","off"):
            name=f"{height}_{mode}"
            variant=path.with_name(name+".miproject")
            save_variant(document,variant,caster,mode=="on")
            cases[name]=variant
    behind_variant=path.with_name("raised_behind.miproject")
    save_variant(raised_behind,behind_variant,caster,True)
    cases["raised_behind"]=behind_variant

    images={}
    coords={}
    for name,path in cases.items():
        assert call("project_action",action="open",path=str(path))["loaded"]
        ready()
        coords[name]={sid:call("get_timeline",save_id=sid)["world_pos"] for sid in (camera,receiver,caster)}
        expected_shift=2000 if name.startswith("raised") else 0
        assert coords[name][camera]==[0,-240,expected_shift]
        assert coords[name][receiver]==[0,0,-1600+expected_shift]
        assert coords[name][caster]==[-30,0,-1450+expected_shift]
        if name=="raised_behind":
            assert call("get_timeline",save_id=behind)["world_pos"]==[0,0,6000]
        assert all(call("get_timeline",save_id=camera)["values"].get(axis,0)==value for axis,value in rotation.items())
        images[name]={}
        for renderer in ("standard","realistic"):
            for pass_name in ("combined","shadows"):
                key=renderer+"_"+pass_name
                png=render(camera,renderer,pass_name,name+"_"+key)
                repeat=render(camera,renderer,pass_name,name+"_"+key+"_repeat")
                assert png==repeat,(name,key)
                images[name][key]=png

    report={"hashes":{name:{key:digest(png) for key,png in img.items()} for name,img in images.items()},
            "diff":{height:{key:changed(images[height+"_on"][key],images[height+"_off"][key])
                            for key in images[height+"_on"]} for height in ("deep","raised")},
            "behind_exact":{key:images["raised_on"][key]==images["raised_behind"][key] for key in images["raised_on"]},
            "world_positions":coords}
    print("SUN_DEPTH_ORACLE",json.dumps(report,sort_keys=True),flush=True)
    opts.report.write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
    assert all(count>64 for count in report["diff"]["raised"].values()) and all(report["behind_exact"].values()),report
    if opts.baseline:
        assert all(count==0 for count in report["diff"]["deep"].values()),report
        print("native sun cascades omit deep receivers beyond legacy range",flush=True)
    else:
        reference=json.loads(opts.reference.read_text(encoding="utf-8"))
        assert all(count>64 for count in report["diff"]["deep"].values()),report
        assert all(report["hashes"][name]==reference["hashes"][name] for name in ("raised_on","raised_off","raised_behind")),report
        print("native deep receivers retain sun shadows and raised controls stay exact",flush=True)
