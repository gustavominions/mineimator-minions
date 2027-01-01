import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import urllib.request

parser=argparse.ArgumentParser(description="native copy rotation neutral orientation regression")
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
for label,parent_scale in (("shear",2),("uniform",1)):
    with tempfile.TemporaryDirectory(prefix="minions-copy-rotation-") as tmp:
        project_root=Path(tmp)
        call("project_action",action="new",name="copy-rotation-"+label,folder=tmp)
        parent=call("create_object",type="controller",name="shared parent",
                    values={"SCA_X":parent_scale,"SCA_Y":1,"SCA_Z":1})["save_id"]
        owner=call("create_object",type="controller",name="rotated owner",parent_save_id=parent,
                   values={"ROT_Z":45})["save_id"]
        target=call("create_object",type="controller",name="same orientation",parent_save_id=parent,
                    values={"ROT_Z":45})["save_id"]
        markers=[]
        target_markers=[]
        for axis,color in zip(("X","Y","Z"),("#E06040","#4080E0","#70D060")):
            values={"POS_"+axis:24,"SCA_X":.25,"SCA_Y":.25,"SCA_Z":.25,"RGB_MUL":color}
            markers.append(call("create_object",type="cube",name=axis+" basis",parent_save_id=owner,values=values)["save_id"])
            target_markers.append(call("create_object",type="controller",name=axis+" target basis",parent_save_id=target,
                                       values={"POS_"+axis:24})["save_id"])
        camera=call("create_object",type="camera",name="basis camera",
                    values={"POS_X":0,"POS_Y":-220,"POS_Z":10,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
        call("set_environment",ground_show=False,sky_clouds_show=False)
        call("set_playback",marker=0,playing=False)
        seed=Path(call("project_action",action="save")["path"])
        seed_bytes=seed.read_bytes()
        doc=json.loads(seed_bytes)
        for row in doc["timelines"]:
            if row["id"] in (owner,target):
                row["scale_resize"]=False
        project=project_root/"no-resize.miproject"
        project.write_text(json.dumps(doc),encoding="utf-8")
        assert call("project_action",action="open",path=str(project))["loaded"]
        call("set_playback",marker=0,playing=False)
        call("select_timelines",save_ids=[camera])
        ids=[parent,owner,target,camera]+markers+target_markers

        def snapshot(name):
            state=call("get_app_state")
            source=project.read_bytes()
            rows={sid:read(sid) for sid in ids}
            owner_basis=basis(owner,markers)
            target_basis=basis(target,target_markers)
            def render():
                raw=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="standard",
                         frame=0,width=192,height=128,samples=1)
                image=base64.b64decode(raw["content"][1]["data"],validate=True)
                assert image.startswith(bytes.fromhex("89504e470d0a1a0a")) and struct.unpack(">II",image[16:24])==(192,128)
                return image
            image=render()
            assert render()==image
            after_state=call("get_app_state")
            after_rows={sid:read(sid) for sid in ids}
            if after_state!=state or after_rows!=rows:
                app_changes={key:[state.get(key),after_state.get(key)] for key in sorted(set(state)|set(after_state))
                             if state.get(key)!=after_state.get(key)}
                row_changes={sid:{key:[rows[sid].get(key),after_rows[sid].get(key)]
                                  for key in sorted(set(rows[sid])|set(after_rows[sid]))
                                  if rows[sid].get(key)!=after_rows[sid].get(key)}
                             for sid in ids if rows[sid]!=after_rows[sid]}
                print("native copy rotation snapshot difference",label,name,
                      json.dumps({"app":app_changes,"rows":row_changes},sort_keys=True),flush=True)
            assert after_state==state and after_rows==rows,(label,name)
            assert project.read_bytes()==source and seed.read_bytes()==seed_bytes
            (root/f"{label}-{name}.png").write_bytes(image)
            print("native copy rotation basis",label,name,json.dumps({"owner":owner_basis,
                  "target":target_basis,"dot":dot(owner_basis[0],owner_basis[1]),
                  "sha256":hashlib.sha256(image).hexdigest()},sort_keys=True),flush=True)
            return owner_basis,target_basis,image

        before=snapshot("before")
        assert same_basis(before[0],before[1])
        assert read(owner)["values"]["ROT_Z"]==read(target)["values"]["ROT_Z"]==45
        if label=="shear":
            assert abs(dot(before[0][0],before[0][1]))>100
        else:
            assert abs(dot(before[0][0],before[0][1]))<1e-5

        result=call("add_modifier",save_id=owner,modifier="copy_rot",values={
            "ROT_TARGET":target,"COPY_ROT_BLEND":0,"COPY_ROT_X":True,"COPY_ROT_Y":True,"COPY_ROT_Z":True})
        assert result["ok"] and result["modifier_save_id"]
        modifier=result["modifier_save_id"]
        ids.append(modifier)
        call("select_timelines",save_ids=[camera])
        zero=snapshot("zero")
        assert same_basis(zero[0],before[0]) and zero[2]==before[2]

        def blend(amount):
            call("set_timeline_values",save_id=modifier,frame=0,values={"COPY_ROT_BLEND":amount})
            call("set_playback",marker=0,playing=False)

        blend(.5)
        half=snapshot("half")
        blend(1)
        full=snapshot("full")
        assert same_basis(half[1],before[1]) and same_basis(full[1],before[1])
        assert read(owner)["values"]["ROT_Z"]==read(target)["values"]["ROT_Z"]==45
        assert half[0]==full[0]==before[0]
        assert half[2]==full[2]==before[2]
        assert call("history_action",action="undo")["ok"]
        undone=snapshot("undo-half")
        assert same_basis(undone[0],half[0]) and undone[2]==half[2]
        assert call("history_action",action="redo")["ok"]
        redone=snapshot("redo-full")
        assert same_basis(redone[0],full[0]) and redone[2]==full[2]

        saved=call("project_action",action="save")
        assert saved["saved"]
        project=Path(saved["path"])
        authored=json.loads(project.read_bytes())
        row=next(t for t in authored["timelines"] if t["id"]==modifier)["keyframes"]["0"]
        assert row["ROT_TARGET"]==target and row.get("COPY_ROT_BLEND",1)==1,row
        assert all(next(t for t in authored["timelines"] if t["id"]==sid)["scale_resize"] is False for sid in (owner,target))
        assert call("project_action",action="open",path=str(project))["loaded"]
        call("set_playback",marker=0,playing=False)
        call("select_timelines",save_ids=[camera])
        reopened=snapshot("reopened")
        assert same_basis(reopened[0],full[0]) and reopened[2]==full[2]

        call("set_timeline_values",save_id=target,frame=0,values={"ROT_Z":90})
        distinct=snapshot("distinct")
        assert delta(distinct[0],full[0])>1 and distinct[2]!=full[2]
        assert call("history_action",action="undo")["ok"]
        restored=snapshot("distinct-undone")
        assert same_basis(restored[0],full[0]) and restored[2]==full[2]
        assert call("history_action",action="redo")["ok"]
        assert same_basis(snapshot("distinct-redone")[0],distinct[0])

        def mask(x,y,z):
            call("set_timeline_values",save_id=modifier,frame=0,values={
                "COPY_ROT_X":x,"COPY_ROT_Y":y,"COPY_ROT_Z":z})
            call("set_playback",marker=0,playing=False)
        mask(True,False,False)
        masked=snapshot("masked-neutral-x")
        assert masked[0]==before[0] and masked[2]==before[2]
        assert same_basis(masked[1],distinct[1])
        mask(False,False,True)
        masked_distinct=snapshot("masked-distinct-z")
        assert same_basis(masked_distinct[0],distinct[0]) and masked_distinct[2]==distinct[2]
        call("set_timeline_values",save_id=target,frame=0,values={"ROT_Z":45.0001})
        call("set_playback",marker=0,playing=False)
        assert abs(read(target)["values"]["ROT_Z"]-45.0001)<1e-9
        tiny=snapshot("masked-tiny-z")
        tiny_angle=math.degrees(math.atan2(-tiny[0][0][1],tiny[0][0][0]))
        assert abs(tiny_angle-45.0001)<1e-5 and abs(tiny_angle-45)>5e-5,tiny_angle
        assert abs(dot(tiny[0][0],tiny[0][1]))<1e-5
        call("set_timeline_values",save_id=target,frame=0,values={"ROT_Z":90})
        mask(True,True,True)
        restored_distinct=snapshot("distinct-restored")
        assert restored_distinct[0]==distinct[0] and restored_distinct[2]==distinct[2]
        if label=="uniform":
            assert same_basis(distinct[0],distinct[1])
            blend(0)
            limit=call("add_modifier",save_id=owner,modifier="limit_rot",values={
                "LIMIT_ROT_MAX_ENABLED_Z":True,"LIMIT_ROT_MAX_Z":30})["modifier_save_id"]
            ids.append(limit)
            call("set_playback",marker=0,playing=False)
            limited=snapshot("limited-reference")
            assert delta(limited[0],zero[0])>1 and limited[2]!=zero[2]
            blend(1)
            constrained=snapshot("limited-copy")
            assert same_basis(constrained[0],limited[0]) and constrained[2]==limited[2]
            assert delta(constrained[0],distinct[0])>1
            assert call("history_action",action="undo")["ok"]
            limited_undo=snapshot("limited-undo")
            assert same_basis(limited_undo[0],limited[0]) and limited_undo[2]==limited[2]
        expected_before={"shear":"d02490f6cc74cdd380595cea8f16b842f07931d4e6615749286447219255d7ea",
                         "uniform":"f46a6728fb1debe718ded9f7d3116ca99c0efe6b9d341a6de53bf9eb018de0bf"}
        expected_distinct={"shear":"5a58dba551904765dc6aaf0cd039a74b213278b377b6aae2f9516516e6f7788f",
                           "uniform":"108d81b619ffde962c6190afde835543fa9ce662e2dbde2812e34a1ff18caf32"}
        assert hashlib.sha256(before[2]).hexdigest()==expected_before[label]
        assert hashlib.sha256(distinct[2]).hexdigest()==expected_distinct[label]
        if label=="uniform":
            assert hashlib.sha256(limited[2]).hexdigest()=="1588dc3a5f7955128bcbcbf33a3757c19474bbf397859526a7935cbfcd11fb3b"
print("native neutral copy rotation preserves inherited basis and genuine rotation controls",flush=True)
