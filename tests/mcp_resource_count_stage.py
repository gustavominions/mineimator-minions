import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import random
import statistics
import struct
import tempfile
import time
import urllib.request
import uuid
import wave
import zlib

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
args=parser.parse_args()
url=f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid=0

def call(name,/,*,raw=False,**arguments):
    global rid
    rid+=1
    data=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                     "params":{"name":name,"arguments":arguments}}).encode()
    req=urllib.request.Request(url,data,{"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=180) as response:
        reply=json.load(response)
    assert "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,arguments,result)
    return result if raw else json.loads(result["content"][0]["text"])

def ready(resources=(),project_file=None,unready=()):
    end=time.monotonic()+120
    while time.monotonic()<end:
        app=call("get_app_state")
        entries={r["save_id"]:r for r in call("list_resources")["resources"]}
        queue=call("render_queue_status")
        same_project=project_file is None or Path(app["project_file"]).resolve()==project_file.resolve()
        if app["assets_ready"] and not app["window_state"] and same_project and queue["editor_idle"]:
            if (all(sid in entries and entries[sid]["ready"] for sid in resources)
                    and all(sid in entries and not entries[sid]["ready"] for sid in unready)): return entries
        time.sleep(.25)
    missing={sid:entries.get(sid) for sid in resources if sid not in entries or not entries[sid]["ready"]}
    raise AssertionError(("resources readiness mismatch",missing,unready,entries,app,queue))

def png(path,rgb):
    def chunk(kind,data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
    raw=b"".join(b"\0"+b"".join(bytes((*rgb,255)) if (x+y)%2 else bytes((rgb[0]//2,rgb[1]//2,rgb[2]//2,255))
            for x in range(16)) for y in range(16))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",16,16,8,6,0,0,0))
                     +chunk(b"IDAT",zlib.compress(raw))+chunk(b"IEND",b""))

def registry():
    loaded={}
    offset=0
    while offset is not None:
        page=call("list_timelines",compact=True,limit=256,offset=offset)
        loaded.update({t["save_id"]:t for t in page["timelines"]})
        offset=page["page"]["next_offset"]
    return loaded

def preview(camera):
    result=call("render_camera_frame",raw=True,camera_save_id=camera,renderer="standard",
                width=960,height=540,frame=0,remove_background=True)
    meta=json.loads(result["content"][0]["text"])
    image=base64.b64decode(result["content"][1]["data"],validate=True)
    assert meta["width"]==960 and meta["height"]==540 and meta["bytes"]==len(image)
    return hashlib.sha256(image).hexdigest()

def save():
    result=call("project_action",action="save")
    assert result["saved"]
    return Path(result["path"]).read_bytes()

def values(sid,frame):
    matches=[k for k in call("get_timeline",save_id=sid)["keyframes"] if k["frame"]==frame]
    assert len(matches)==1,matches
    return matches[0]["values"]

def edit(sid,res,legacy,oracle=False):
    start=time.perf_counter_ns()
    result=call("set_timeline_values",save_id=sid,frame=0,values={"TEXTURE_OBJ":res},
                native_count_legacy=legacy,native_count_oracle=oracle)
    wall=(time.perf_counter_ns()-start)/1e6
    metrics=result["native_counts"]
    assert metrics["calls"]>0 and metrics["keys"]>=6000 and metrics["refs"]>=metrics["keys"]*3,metrics
    assert metrics["mismatch"]==0,metrics
    if legacy: assert metrics["arrays"]>=2*metrics["keys"],metrics
    else: assert metrics["arrays"]==0,metrics
    assert values(sid,0)["TEXTURE_OBJ"]==res,values(sid,0)
    return metrics,wall

with tempfile.TemporaryDirectory(prefix="native-resource-count-",ignore_cleanup_errors=True) as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="resource counts",folder=str(root/"project"))
    textures=[]
    for label,rgb in (("albedo-a",(220,55,40)),("albedo-b",(35,110,230)),("material",(160,80,220)),("normal",(127,127,255))):
        file=root/(label+".png")
        png(file,rgb)
        sid=call("import_asset",type="texture",path=str(file))["save_id"]
        textures.append(sid)
        ready(textures)
    a,b,mat,norm=textures
    font_file=root/"count-fixture.ttf"
    font_file.write_bytes((Path(__file__).resolve().parents[1]/"Assets/Data/Fonts/notomono_regular.ttf").read_bytes())
    font=call("import_asset",type="font",path=str(font_file))["save_id"]
    ready((*textures,font))
    noise=root/"noise.wav"
    rng=random.Random(7261)
    with wave.open(str(noise),"wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(16000)
        out.writeframes(b"".join(struct.pack("<h",rng.randrange(-2048,2048)) for _ in range(8000)))
    sound=call("import_asset",type="sound",path=str(noise))["save_id"]
    resources=(*textures,font,sound)
    ready(resources)
    camera=call("create_object",type="camera",name="count camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-180,50],target=[0,0,20])
    call("set_environment",sky_clouds_show=False,ground_show=False)
    cube=call("create_object",type="cube",name="animated texture seed",
                values={"SCA_X":5,"SCA_Y":5,"SCA_Z":5,"RGB_MUL":"#FFFFFF"})["save_id"]
    call("bind_resource",save_id=cube,resource_save_id=a,slot="texture")
    call("bind_resource",save_id=cube,resource_save_id=mat,slot="material")
    call("bind_resource",save_id=cube,resource_save_id=norm,slot="normal")
    for index,frame in enumerate(range(0,18,3)):
        call("add_keyframe",save_id=cube,frame=frame,values={"POS_X":index*2,"POS_Z":index,
            "TEXTURE_OBJ":(a,b,"default","none",a,b)[index],
            "TEXTURE_MATERIAL_OBJ":mat,"TEXTURE_NORMAL_OBJ":norm,"TRANSITION":"linear"})
    text=call("create_object",type="text",name="text reference")["save_id"]
    call("bind_resource",save_id=text,resource_save_id=font,slot="font")
    call("add_keyframe",save_id=text,frame=0,values={"TEXT":"asset fixture","TEXT_FONT":font,"POS_X":200})
    audio=call("create_object",type="audio_track",name="noise reference")["save_id"]
    call("add_keyframe",save_id=audio,frame=0,values={"SOUND_OBJ":sound,"SOUND_VOLUME":.5})
    call("set_playback",marker=0,playing=False)
    authored=call("set_timeline_values",save_id=cube,frame=0,values={"TEXTURE_OBJ":a},
                  native_count_legacy=False,native_count_oracle=True)["native_counts"]
    assert authored["calls"]>0 and authored["mismatch"]==0,authored
    assert {row[1]:row[2] for row in authored["counts"]}.get(sound,0)>0,authored
    path=Path(call("project_action",action="save")["path"])
    doc=json.loads(path.read_bytes())
    sound_path=path.parent/"noise.wav"
    if sound_path.exists():
        assert sound_path.read_bytes()==noise.read_bytes()
        sound_path.unlink()
    assert noise.is_file() and not sound_path.exists()
    print("native count deliberate missing sound",sound,flush=True)
    records={t["id"]:t for t in doc["timelines"]}
    seed=records[cube]
    assert len(seed["keyframes"])==6,seed
    occupied=set(records)
    parent=seed.get("parent")
    root_index=max(t["parent_tree_index"] for t in records.values() if t.get("parent")==parent)+1
    clones=[]
    for n in range(1000):
        sid=uuid.uuid4().hex[:len(cube)]
        while sid in occupied: sid=uuid.uuid4().hex[:len(cube)]
        occupied.add(sid)
        t=copy.deepcopy(seed)
        t["id"]=sid
        t["name"]="texture track "+str(n)
        t["parent_tree_index"]=root_index+n
        t["hide"]=int(n>=64)
        for key in t["keyframes"].values():
            key["SCA_X"]=key["SCA_Y"]=key["SCA_Z"]=1
            key["POS_X"]=key.get("POS_X",0)+(n%16-8)*18
            key["POS_Y"]=220+(n//16)*18
            key["POS_Z"]=key.get("POS_Z",0)+(n%4)*18
        clones.append(t)
    doc["timelines"].extend(clones)
    order=(True,False,False,True,False,True,True,False)
    for maps in (True,False):
        case=copy.deepcopy(doc)
        case.setdefault("render",{}).setdefault("materials",{})["material_maps"]=maps
        path.write_text(json.dumps(case),encoding="utf-8")
        opened=call("project_action",action="open",path=str(path),native_count_legacy=False,native_count_oracle=True)
        assert opened["loaded"] and opened["native_counts"]["mismatch"]==0,opened
        print("native count reopen",maps,flush=True)
        entries=ready((*textures,font),path,unready=(sound,))
        assert entries[sound]["filename"]=="noise.wav" and not sound_path.exists()
        assert values(audio,0)["SOUND_OBJ"]==sound
        loaded=registry()
        assert not (occupied-set(loaded)),(len(occupied),len(loaded))
        call("set_playback",marker=0,playing=False)
        canonical=save()
        original_png=preview(camera)
        assert values(cube,0)["TEXTURE_OBJ"]==a
        visible=call("get_timeline",save_id=cube)
        print("native count visible target",visible["save_id"],values(cube,0),flush=True)
        metrics,_=edit(cube,b,False,oracle=True)
        assert metrics["material_maps"]==maps,metrics
        count_by_sid={row[1]:row[2] for row in metrics["counts"]}
        for sid in (a,b,font):
            assert count_by_sid.get(sid,0)>0,(sid,count_by_sid)
        assert sound in count_by_sid and count_by_sid[sound]==0,count_by_sid
        if maps:
            for sid in (mat,norm): assert count_by_sid.get(sid,0)>0,(sid,count_by_sid)
        expected_counts=metrics["counts"]
        expected_bytes=save()
        changed_png=preview(camera)
        assert changed_png!=original_png,(changed_png,original_png)
        call("history_action",action="undo")
        assert values(cube,0)["TEXTURE_OBJ"]==a
        call("history_action",action="redo")
        assert values(cube,0)["TEXTURE_OBJ"]==b
        assert preview(camera)==changed_png
        call("history_action",action="undo")
        assert values(cube,0)["TEXTURE_OBJ"]==a
        assert preview(camera)==original_png
        rows=[]
        for trial,legacy in enumerate((True,False)+order):
            metrics,wall=edit(cube,b,legacy)
            assert metrics["material_maps"]==maps and metrics["counts"]==expected_counts,(maps,trial)
            assert save()==expected_bytes,(maps,trial)
            if trial>=2:
                row=(legacy,metrics["ms"],wall,metrics["calls"],metrics["arrays"],metrics["refs"],metrics["keys"])
                rows.append(row)
                print("native resource count trial",maps,"legacy" if legacy else "direct",*row[1:],flush=True)
            call("history_action",action="undo")
            assert values(cube,0)["TEXTURE_OBJ"]==a
        medians={}
        for legacy in (True,False):
            selected=[r for r in rows if r[0]==legacy]
            medians[legacy]=[statistics.median(r[i] for r in selected) for i in range(1,7)]
            print("native resource count median",maps,"legacy" if legacy else "direct",*medians[legacy],flush=True)
        assert medians[True][2]==medians[False][2] and medians[True][4:]==medians[False][4:],medians
        assert medians[True][3]>0 and medians[False][3]==0,medians
        restored=save()
        assert preview(camera)==original_png
        assert call("project_action",action="open",path=str(path))["loaded"]
        ready((*textures,font),path,unready=(sound,))
        assert values(audio,0)["SOUND_OBJ"]==sound and not sound_path.exists()
        assert preview(camera)==original_png
        assert save()==restored
        assert not (occupied-set(registry()))
    print("native resource counts: exact all resource/template counts, 6000+ keys, maps on/off, canonical save, PNG and history passed",flush=True)
