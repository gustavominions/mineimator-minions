import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request

parser=argparse.ArgumentParser(description="native disabled copy rotation preserves independent rotation consumers")
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=False)
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid=0


def call(name,/,*,raw=False,**args):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}}).encode()
    request=urllib.request.Request(url,data,headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(request,timeout=120) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def near(a,b,tol=1e-5):
    return len(a)==len(b) and all(abs(x-y)<=tol for x,y in zip(a,b))


def same_basis(a,b):
    return all(near(x,y) for x,y in zip(a,b))


def delta(a,b):
    return max(abs(x-y) for u,v in zip(a,b) for x,y in zip(u,v))


def dot(a,b):
    return sum(x*y for x,y in zip(a,b))


def read(sid):
    return call("get_timeline",save_id=sid)


def basis(owner,markers):
    origin=read(owner)["world_pos"]
    return [[p-o for p,o in zip(read(sid)["world_pos"],origin)] for sid in markers]



assert call("get_app_state")["assets_ready"]
cases=[]
with tempfile.TemporaryDirectory(prefix="minions-copy-rotation-disabled-") as tmp:
    base=Path(tmp).resolve()
    for label,scale in (("uniform",1),("shear",2)):
        folder=base/label
        call("project_action",action="new",name="rotation-disabled-"+label,folder=str(folder))
        parent=call("create_object",type="controller",name="scaled parent",
                    values={"SCA_X":scale,"SCA_Y":1,"SCA_Z":1,"POS_X":500})["save_id"]
        owner=call("create_object",type="controller",name="rotation source",parent_save_id=parent,
                    values={"ROT_Z":45})["save_id"]
        target=call("create_object",type="controller",name="rotation target",
                    values={"ROT_Z":90})["save_id"]
        follower=call("create_object",type="controller",name="rotation consumer")["save_id"]
        source_points=[]
        marks=[]
        for axis,color in zip(("X","Y","Z"),("#E06040","#4080E0","#70D060")):
            source_points.append(call("create_object",type="cube",name=axis+" source basis",
                parent_save_id=owner,values={"POS_"+axis:24,"SCA_X":.25,"SCA_Y":.25,"SCA_Z":.25,"RGB_MUL":color})["save_id"])
            marks.append(call("create_object",type="cube",name=axis+" consumer basis",
                parent_save_id=follower,values={"POS_"+axis:24,"SCA_X":.25,"SCA_Y":.25,"SCA_Z":.25,
                "RGB_MUL":color})["save_id"])
        camera=call("create_object",type="camera",name="basis camera",
                    values={"POS_X":0,"POS_Y":-220,"POS_Z":10,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
        source_camera=call("create_object",type="camera",name="source camera",
                    values={"POS_X":500,"POS_Y":-400,"POS_Z":35,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
        call("set_environment",ground_show=False,sky_clouds_show=False)
        rotate=call("add_modifier",save_id=follower,modifier="copy_rot",values={
            "ROT_TARGET":owner,"COPY_ROT_BLEND":1,"COPY_ROT_X":True,"COPY_ROT_Y":True,"COPY_ROT_Z":True})["modifier_save_id"]
        call("set_playback",marker=0,playing=False)
        seed=Path(call("project_action",action="save")["path"])
        seed_bytes=seed.read_bytes()
        doc=json.loads(seed_bytes)
        next(row for row in doc["timelines"] if row["id"]==owner)["scale_resize"]=False
        project=folder/"no-resize.miproject"
        project.write_text(json.dumps(doc),encoding="utf-8")
        assert call("project_action",action="open",path=str(project))["loaded"]
        ids=[parent,owner,target,follower,rotate,camera,source_camera]+source_points+marks

        def sample(name):
            call("set_playback",marker=0,playing=False)
            call("select_timelines",save_ids=[camera])
            state=call("get_app_state")
            source=project.read_bytes()
            rows={sid:read(sid) for sid in ids}
            source_basis=basis(owner,source_points)
            follower_basis=basis(follower,marks)
            images={}
            source_images={}
            for mode in ("standard","realistic"):
                def render(selected_camera):
                    result=call("render_camera_frame",raw=True,camera_save_id=selected_camera,
                                renderer=mode,frame=0,width=192,height=128,samples=2 if mode=="realistic" else 1)
                    png=base64.b64decode(result["content"][1]["data"],validate=True)
                    assert png.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II",png[16:24])==(192,128)
                    return png
                image=render(camera)
                assert render(camera)==image
                source_image=render(source_camera)
                assert render(source_camera)==source_image
                (root/f"{label}-{name}-source-{mode}.png").write_bytes(source_image)
                source_images[mode]=source_image
                (root/f"{label}-{name}-{mode}.png").write_bytes(image)
                images[mode]=image
            assert call("get_app_state")==state and {sid:read(sid) for sid in ids}==rows,(label,name)
            assert project.read_bytes()==source and seed.read_bytes()==seed_bytes
            print("native disabled copy rotation sample",label,name,json.dumps({
                "source_pos":rows[owner]["world_pos"],"source_basis":source_basis,
                "source_xy_dot":dot(source_basis[0],source_basis[1]),"consumer_basis":follower_basis,
                "consumer_angle":math.degrees(math.atan2(-follower_basis[0][1],follower_basis[0][0])),
                "png":{k:hashlib.sha256(v).hexdigest() for k,v in images.items()},
                "source_png":{k:hashlib.sha256(v).hexdigest() for k,v in source_images.items()}},sort_keys=True),flush=True)
            return rows[owner]["world_pos"],source_basis,follower_basis,images,source_images

        def same_consumer(a,b):
            return a[2]==b[2] and a[3]==b[3]

        before=sample("before")
        assert before[0]==[500,0,0]
        assert abs(math.degrees(math.atan2(-before[2][0][1],before[2][0][0]))-45)<1e-5
        assert abs(dot(before[1][0],before[1][1]))>100 if scale==2 else abs(dot(before[1][0],before[1][1]))<1e-5
        modifier=call("add_modifier",save_id=owner,modifier="copy_rot",values={
            "ROT_TARGET":target,"COPY_ROT_BLEND":0,"COPY_ROT_X":True,
            "COPY_ROT_Y":True,"COPY_ROT_Z":True})["modifier_save_id"]
        assert modifier
        ids.append(modifier)
        zero=sample("zero")
        assert zero[0]==before[0] and zero[1]==before[1] and zero[4]==before[4]
        call("set_timeline_values",save_id=modifier,frame=0,values={"COPY_ROT_BLEND":1,"COPY_ROT_X":False,"COPY_ROT_Y":False,"COPY_ROT_Z":False})
        active=sample("all-axes-disabled")
        assert active[0]==before[0] and active[1]==before[1] and active[4]==before[4]
        assert call("history_action",action="undo")["ok"]
        undone=sample("undo")
        assert undone==zero
        assert call("history_action",action="redo")["ok"]
        redone=sample("redo")
        assert redone==active
        project=Path(call("project_action",action="save")["path"])
        authored=json.loads(project.read_bytes())
        key=next(row for row in authored["timelines"] if row["id"]==modifier)["keyframes"]["0"]
        assert key["ROT_TARGET"]==target and key.get("COPY_ROT_BLEND",1)==1 and all(not key.get("COPY_ROT_"+axis,True) for axis in ("X","Y","Z")),key
        assert call("project_action",action="open",path=str(project))["loaded"]
        restored=sample("reopened")
        assert restored==active
        call("set_timeline_values",save_id=modifier,frame=0,values={"COPY_ROT_Z":True})
        distinct=sample("distinct")
        assert distinct[0]==before[0]
        assert not same_basis(distinct[1],before[1]) and all(distinct[4][mode]!=before[4][mode] for mode in before[4])
        assert abs(math.degrees(math.atan2(-distinct[2][0][1],distinct[2][0][0]))-90)<1e-5
        assert all(distinct[3][k]!=before[3][k] for k in before[3])
        assert call("history_action",action="undo")["ok"]
        assert sample("distinct-undo")==active
        exact=[same_consumer(zero,before),same_consumer(active,before)]
        print("native disabled copy rotation result",label,json.dumps({
            "exact":exact,"consumer_basis_delta":[delta(zero[2],before[2]),delta(active[2],before[2])],
            "exact_png":[{k:row[3][k]==before[3][k] for k in before[3]} for row in (zero,active)]}),flush=True)
        cases.append({"label":label,"exact":exact})
    folder=Path(tempfile.mkdtemp(prefix=".rotation-disabled-release-",dir=root)).resolve()
    call("project_action",action="new",name="rotation-disabled-release",folder=str(folder))
    deadline=time.monotonic()+30
    while time.monotonic()<deadline:
        state=call("get_app_state")
        diagnostics=call("get_asset_diagnostics")
        if state["assets_ready"] and not state["window_state"] and not state["placing"] and not state["project_changed"] and state["timeline_count"]==0 and Path(state["project_folder"]).resolve()==folder and not diagnostics["project_loading"]:
            break
        time.sleep(.25)
    else:
        raise AssertionError(("fixture project was not released",state,diagnostics))
assert not base.exists()
print("native disabled copy rotation controls",json.dumps(cases,sort_keys=True),flush=True)
assert all(all(row["exact"]) for row in cases),"disabled Copy Rotation changed an independent native rotation consumer"
print("native disabled copy rotation preserves rotation consumers, own geometry, render and history",flush=True)
