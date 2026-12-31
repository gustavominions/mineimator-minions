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

def render(camera):
    state=ready()
    images={}
    for renderer in ("standard","realistic","quick"):
        result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer=renderer,
                    frame=0,width=160,height=120,samples=2)
        png=base64.b64decode(result["content"][1]["data"],validate=True)
        assert png[:8]==bytes.fromhex("89504e470d0a1a0a") and struct.unpack(">II",png[16:24])==(160,120)
        images[renderer]=png
    assert call("get_app_state")==state
    return images

def hashes(images):
    return {renderer:hashlib.sha256(png).hexdigest() for renderer,png in images.items()}

def changed(a,b):
    count={}
    for renderer in ("standard","realistic","quick"):
        first=Image.open(io.BytesIO(a[renderer])).convert("RGBA")
        second=Image.open(io.BytesIO(b[renderer])).convert("RGBA")
        assert first.size==second.size==(160,120)
        count[renderer]=sum(p!=q for p,q in zip(first.getdata(),second.getdata()))
    return count

def central(images):
    result={}
    for renderer,png in images.items():
        im=Image.open(io.BytesIO(png)).convert("RGB")
        pixels=list(im.crop((76,56,84,64)).getdata())
        result[renderer]=[round(sum(x[c] for x in pixels)/len(pixels),4) for c in range(3)]
    return result

def source(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))

def timeline_rows(document):
    return {row["id"]:row for row in document["timelines"]}

def authored(sid):
    row=call("get_timeline",save_id=sid)
    return {"save_id":row["save_id"],"type_id":row["type_id"],"name":row["name"],
            "hide":row["hide"],"lock":row["lock"],"world_pos":row["world_pos"],"values":row["values"],
            "renderer_visibility":row["renderer_visibility"],
            "keyframes":[{k:v for k,v in key.items() if k not in ("id","selected")} for key in row["keyframes"]]}

ready()
with tempfile.TemporaryDirectory(prefix="minions-fog-depth-order-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="fog depth order",folder=str(root/"project"))
    cameras={}
    for name,y in (("front",-300),("back",300)):
        sid=call("create_object",type="camera",name=name)["save_id"]
        call("camera_look_at",save_id=sid,pos=[0,y,24],target=[0,0,24])
        values=call("get_timeline",save_id=sid)["values"]
        call("set_timeline_values",save_id=sid,values={axis:round(values.get(axis,0)) for axis in ("ROT_X","ROT_Z")})
        call("set_timeline_values",save_id=sid,values={"CAM_FOV":48})
        cameras[name]=sid
    call("set_environment",sunlight_strength=1,sunlight_volume_strength=1,sunlight_color="#FFFFFF",
         ambient_color="#000000",sky_color="#101010",sky_time=0,twilight=False,ground_show=False,
         sky_clouds_show=False,fog_show=False,wind=False,wind_strength=0,brightness=1)
    def check_sun():
        env=call("get_environment")
        assert env["sunlight_strength"]==1 and env["sunlight_volume_strength"]==1 and env["sunlight_color"]=="#FFFFFF",env
    check_sun()
    fog={}
    colors={}
    for name,y,color,rotation in (("red",-80,"#FF2020",17),("blue",80,"#2020FF",-17)):
        sid=call("create_object",type="cube",name=name,values={"POS_Y":y,"POS_Z":24,
             "ROT_Z":rotation,"SCA_X":5,"SCA_Y":2,"SCA_Z":5,
             "FOG_VOLUME_ENABLED":True,"FOG_VOLUME_DENSITY":.035,"FOG_VOLUME_SCATTERING":1,
             "FOG_VOLUME_ABSORPTION":1,"FOG_VOLUME_COLOR":color,
             "FOG_VOLUME_EXTINCTION_COLOR":"#FFFFFF","WIND_INFLUENCE":0})["save_id"]
        fog[name]=sid
        r,g,b=(int(color[n:n+2],16) for n in (1,3,5))
        colors[name]=r | (g<<8) | (b<<16)
        values=authored(sid)["values"]
        assert values["FOG_VOLUME_COLOR"]==colors[name] and values["FOG_VOLUME_DENSITY"]==.035,values
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[])
    saved=call("project_action",action="save")
    assert saved["saved"]
    path=Path(saved["path"])
    disjoint=source(path)
    for name,y in (("red",-8),("blue",8)):
        call("set_timeline_values",save_id=fog[name],frame=0,values={"POS_Y":y})
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[])
    assert call("project_action",action="save")["saved"]
    overlap=source(path)

    def ordered_doc(document,first,second,hidden=()):
        result=copy.deepcopy(document)
        rows=timeline_rows(result)
        originals=timeline_rows(document)
        a,b=rows[fog[first]],rows[fog[second]]
        assert a["parent"]==b["parent"] and a["parent_tree_index"]!=b["parent_tree_index"]
        a["parent_tree_index"],b["parent_tree_index"]=sorted((a["parent_tree_index"],b["parent_tree_index"]))
        for name in hidden:
            rows[fog[name]]["hide"]=True
        checked=copy.deepcopy(result)
        check_rows=timeline_rows(checked)
        for name in ("red","blue"):
            check_rows[fog[name]]["parent_tree_index"]=originals[fog[name]]["parent_tree_index"]
            if name in hidden:
                check_rows[fog[name]]["hide"]=originals[fog[name]]["hide"]
        assert checked==document,"Unexpected source project mutation"
        return result
    cases={
        "disjoint_red_first":(ordered_doc(disjoint,"red","blue"),["red","blue"]),
        "disjoint_blue_first":(ordered_doc(disjoint,"blue","red"),["blue","red"]),
        "red_only":(ordered_doc(disjoint,"red","blue",("blue",)),["red","blue"]),
        "blue_only":(ordered_doc(disjoint,"red","blue",("red",)),["red","blue"]),
        "dark":(ordered_doc(disjoint,"red","blue",("red","blue")),["red","blue"]),
        "overlap_red_first":(ordered_doc(overlap,"red","blue"),["red","blue"]),
        "overlap_blue_first":(ordered_doc(overlap,"blue","red"),["blue","red"])}
    variants={}
    for name,(document,expected_order) in cases.items():
        variant=path.with_name(name+".miproject")
        variant.write_text(json.dumps(document,ensure_ascii=False,separators=(",",":")),encoding="utf-8")
        assert source(variant)==document
        variants[name]=(variant,expected_order)

    images={}
    author={}
    repeats={}
    orders={}
    for name,(variant,expected_order) in variants.items():
        assert call("project_action",action="open",path=str(variant))["loaded"]
        ready()
        order=call("list_timelines",limit=128,compact=True)["timelines"]
        actual=[row["save_id"] for row in order if row["save_id"] in fog.values()]
        assert actual==[fog[k] for k in expected_order],(name,actual,expected_order)
        orders[name]=expected_order
        author[name]={k:authored(sid) for k,sid in {**fog,**cameras}.items()}
        check_sun()
        assert all(author[name][k]["values"]["FOG_VOLUME_COLOR"]==colors[k] for k in fog),author[name]
        images[name]={view:render(sid) for view,sid in cameras.items()}
        repeats[name]={view:render(sid) for view,sid in cameras.items()}
        print("FOG_ORDER_CASE",name,expected_order,{view:hashes(png) for view,png in images[name].items()},flush=True)

    correct={"front":images["disjoint_blue_first"]["front"],"back":images["disjoint_red_first"]["back"]}
    wrong={"front":images["disjoint_red_first"]["front"],"back":images["disjoint_blue_first"]["back"]}
    neutral={name:{view:hashes(png) for view,png in images[name].items()}
             for name in ("red_only","blue_only","dark","overlap_red_first","overlap_blue_first")}
    controls={name:{view:changed(images["dark"][view],images[name][view]) for view in cameras}
              for name in ("red_only","blue_only")}
    diff={view:changed(correct[view],wrong[view]) for view in cameras}
    overlap_diff={view:changed(images["overlap_red_first"][view],images["overlap_blue_first"][view]) for view in cameras}
    center={name:{view:central(png) for view,png in views.items()} for name,views in images.items()}
    report={"neutral":neutral,"correct":{view:hashes(png) for view,png in correct.items()},
            "wrong":{view:hashes(png) for view,png in wrong.items()},"distances":diff,
            "overlap_distances":overlap_diff,"controls":controls,"center":center,"orders":orders,
            "repeat_exact":{name:repeats[name]==images[name] for name in images}}
    print("FOG_DEPTH_ORDER_ORACLE",json.dumps(report,sort_keys=True),flush=True)
    opts.report.write_text(json.dumps(report,sort_keys=True),encoding="utf-8")
    assert all(report["repeat_exact"].values()),report["repeat_exact"]
    assert author["disjoint_red_first"]==author["disjoint_blue_first"],"Authored disjoint scene differs"
    assert author["overlap_red_first"]==author["overlap_blue_first"],"Authored overlap scene differs"
    for name,hidden in (("red_only",("blue",)),("blue_only",("red",)),("dark",("red","blue"))):
        expected=copy.deepcopy(author["disjoint_red_first"])
        for k in hidden:
            expected[k]["hide"]=True
        assert author[name]==expected,(name,author[name],expected)
    for view in cameras:
        for renderer in ("standard","realistic"):
            assert controls["red_only"][view][renderer]>64 and controls["blue_only"][view][renderer]>64,controls
            assert overlap_diff[view][renderer]>64,overlap_diff
            red=center["red_only"][view][renderer]
            blue=center["blue_only"][view][renderer]
            assert red[0]>red[2]+8 and blue[2]>blue[0]+8,(view,renderer,red,blue)
    for renderer in ("standard","realistic"):
        front_correct=central(correct["front"])[renderer]
        back_correct=central(correct["back"])[renderer]
        assert front_correct[0]>front_correct[2]+8 and back_correct[2]>back_correct[0]+8,(renderer,front_correct,back_correct)
    if opts.baseline:
        for renderer in ("standard","realistic"):
            assert diff["front"][renderer]>64 and diff["back"][renderer]>64,diff
            front_wrong=central(wrong["front"])[renderer]
            back_wrong=central(wrong["back"])[renderer]
            assert front_wrong[2]>front_wrong[0]+8 and back_wrong[0]>back_wrong[2]+8,(renderer,front_wrong,back_wrong)
        print("native baseline reproduces depth-separated fog composition in timeline order",flush=True)
    else:
        reference=json.loads(opts.reference.read_text(encoding="utf-8"))
        assert report["neutral"]==reference["neutral"] and report["correct"]==reference["correct"],(report,reference)
        assert all(correct[view]==wrong[view] for view in cameras),diff
        print("native disjoint fog composes back to front from both camera directions, exact overlapping and one-layer controls passed",flush=True)
