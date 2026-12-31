import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import re
import statistics
import struct
import tempfile
import time
import urllib.request
import zlib

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--flag",required=True,type=Path)
parser.add_argument("--editor-log",required=True,type=Path)
opts=parser.parse_args()
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0

def call(name, /, raw=False, **args):
    global rid
    rid+=1
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])

names=("query","configs","owned","repeat","changed","first","unknown","context_mismatch",
       "checked","mismatch","param_cpu_ns","owned_cpu_ns","repeat_cpu_ns","created","deleted","reused",
       "duplicate","updates","mips")
pattern=r"SAMPLER_PARAM_AUDIT\s+"+r"\s+".join([r"(\d+)"]*len(names))

def records():
    raw=opts.editor_log.read_text(encoding="utf-8",errors="replace")
    return [dict(zip(names,map(int,m))) for m in re.findall(pattern,raw)]

def render(camera,renderer,query=False,render_pass="combined",width=320,height=180):
    if query:
        opts.flag.write_text("query\n",encoding="ascii")
    else:
        opts.flag.unlink(missing_ok=True)
    before=len(records())
    start=time.perf_counter()
    reply=call("render_camera_frame",raw=True,camera_save_id=camera,frame=0,renderer=renderer,
               width=width,height=height,samples=1,profile=True,remove_background=True,render_pass=render_pass)
    elapsed=(time.perf_counter()-start)*1000
    png=base64.b64decode(reply["content"][1]["data"],validate=True)
    assert png[:8]==b"\x89PNG\r\n\x1a\n"
    assert int.from_bytes(png[16:20],"big")==width and int.from_bytes(png[20:24],"big")==height
    meta=json.loads(reply["content"][0]["text"])
    log=records()
    assert len(log)==before+1,(before,log[-3:])
    sample=log[-1]
    assert sample["query"]==int(query)
    assert sample["configs"]==sample["owned"]+sample["unknown"]+sample["context_mismatch"]
    assert sample["owned"]==sample["repeat"]+sample["changed"]+sample["first"]
    assert sample["checked"]<=sample["repeat"] and sample["mismatch"]==0,sample
    assert sample["duplicate"]==0 and sample["context_mismatch"]==0,sample
    assert 0<=sample["repeat_cpu_ns"]<=sample["owned_cpu_ns"]<=sample["param_cpu_ns"],sample
    if not query:
        assert sample["checked"]==0
    return {"audit":sample,"render_ms":meta["timing_ms"]["render"],"total_ms":meta["timing_ms"]["total"],
            "wall_ms":elapsed,"pass_ms":meta.get("render_pass_ms",{}),"png_sha256":hashlib.sha256(png).hexdigest()}

def study(label,camera,renderer,render_pass="combined",width=320,height=180):
    warm=render(camera,renderer,False,render_pass,width,height)
    timed=[render(camera,renderer,False,render_pass,width,height) for _ in range(4)]
    queried=[render(camera,renderer,True,render_pass,width,height) for _ in range(2)]
    expected=warm["png_sha256"]
    assert all(s["png_sha256"]==expected for s in timed+queried),(label,renderer,render_pass)
    assert any(s["audit"]["owned"]>0 for s in timed),(label,renderer,render_pass,timed)
    report={"workload":label,"renderer":renderer,"render_pass":render_pass,"width":width,"height":height,
            "timed":timed,"actual_state_audit":queried,"render_median_ms":statistics.median(s["render_ms"] for s in timed),
            "repeated_parameter_call_cpu_median_ms":statistics.median(s["audit"]["repeat_cpu_ns"]/1e6 for s in timed)}
    print(json.dumps(report,sort_keys=True),flush=True)
    opts.flag.unlink(missing_ok=True)
    return expected,report

def png(path,w,h,a,b):
    def chunk(tag,data):
        return struct.pack(">I",len(data))+tag+data+struct.pack(">I",zlib.crc32(tag+data)&0xffffffff)
    row_a=b"".join(bytes(a if (x//16)%2==0 else b) for x in range(w))
    row_b=b"".join(bytes(b if (x//16)%2==0 else a) for x in range(w))
    raw=b"".join(b"\x00"+(row_a if (y//16)%2==0 else row_b) for y in range(h))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,6,0,0,0))+
                     chunk(b"IDAT",zlib.compress(raw))+chunk(b"IEND",b""))
    return path

def resource(path):
    result=call("import_asset",path=str(path),type="texture")
    assert result["ready"],result
    return result["save_id"]

def bind(sid,slot,res):
    result=call("bind_resource",save_id=sid,slot=slot,resource_save_id=res)
    assert result["ok"] and result["resource_save_id"]==res,result

def open_scene(path):
    assert call("project_action",action="open",path=str(path))["loaded"]
    deadline=time.monotonic()+30
    while not call("get_app_state")["assets_ready"]:
        assert time.monotonic()<deadline
        time.sleep(.05)

assert call("get_app_state")["assets_ready"]
opts.flag.unlink(missing_ok=True)
with tempfile.TemporaryDirectory(prefix="minions-sampler-audit-") as tmp:
    root=Path(tmp)
    scene=root/"scene"
    call("project_action",action="new",name="sampler-audit",folder=str(scene))
    call("set_environment",ground_show=False,sky_clouds_show=False,wind=False,sky_time=50)
    camera=call("create_object",type="camera",name="camera")["save_id"]
    light=call("create_object",type="point_light",name="point shadow",values={
        "POS_X":-40,"POS_Y":30,"POS_Z":100,"LIGHT_RANGE":400,"LIGHT_STRENGTH":2})["save_id"]
    colors=[((190,64,45,255),(70,140,205,255)),((40,155,65,255),(230,185,45,255)),
            ((120,60,185,255),(65,190,180,255)),((210,95,45,255),(30,45,85,255))]
    diffuse=[resource(png(root/f"diffuse-{i}.png",2048,2048,a,b)) for i,(a,b) in enumerate(colors)]
    normal=resource(png(root/"normal.png",1024,1024,(128,128,255,255),(140,118,253,255)))
    material=resource(png(root/"material.png",1024,1024,(128,45,0,255),(200,80,10,255)))
    cubes=[]
    for i,sid in enumerate(diffuse):
        cube=call("create_object",type="cube",name=f"atlas cube {i}",values={"POS_X":(i-1.5)*20,"POS_Y":0,"POS_Z":8})["save_id"]
        bind(cube,"texture",sid)
        bind(cube,"normal",normal)
        bind(cube,"material",material)
        call("set_timeline_values",save_id=cube,frame=0,values={"POS_X":(i-1.5)*20,"POS_Y":0,"POS_Z":8,
             "SCA_X":1,"SCA_Y":1,"SCA_Z":1,"ROUGHNESS":.2+i*.1,"METALLIC":.1+i*.1})
        cubes.append(cube)
    block_types=("grass_block","glass","stone","oak_leaves")
    blocks=[]
    for i,name in enumerate(block_types):
        block=call("create_object",type="block",block_name=name,name=name,
                   values={"POS_X":(i-1.5)*20,"POS_Y":20,"POS_Z":8})["save_id"]
        call("set_timeline_values",save_id=block,frame=0,values={"POS_X":(i-1.5)*20,"POS_Y":20,"POS_Z":8})
        blocks.append(block)
    call("camera_look_at",save_id=camera,pos=[0,-150,90],target=[0,10,8])
    saved=call("project_action",action="save")
    assert saved["saved"]
    seed=Path(saved["path"])
    original=seed.read_bytes()
    doc=json.loads(original)
    resources={r["id"]:r for r in doc["resources"]}
    resources[material]["material_format"]=2
    by_id={t["id"]:t for t in doc["timelines"]}
    for sid,name in zip(blocks,block_types):
        assert by_id[sid]["block"]["name"]==name
    dense=copy.deepcopy(doc)
    root_parent=by_id[cubes[0]]["parent"]
    first_index=max(t["parent_tree_index"] for t in by_id.values() if t["parent"]==root_parent)+1
    cube_clone_ids=set()
    for i in range(248):
        source=(cubes if i<124 else blocks)[i%4]
        record=copy.deepcopy(by_id[source])
        record.update(id=f"T{i:015X}",name=f"mixed {i}",parent_tree_index=first_index+i)
        for values in record["keyframes"].values():
            values["POS_X"]=((i%16)-7.5)*20
            values["POS_Y"]=(i//16+1)*20
            values["POS_Z"]=8
        dense["timelines"].append(record)
        if i<124:
            cube_clone_ids.add(record["id"])
    expected={}
    all_reports=[]
    for mode in ("stable","switch","stable"):
        variant=copy.deepcopy(dense)
        variant["render"]["graphics"]["texture_filtering"]=True
        variant["render"]["graphics"]["texture_filtering_level"]=2 if mode=="switch" else 0
        variant["render"]["materials"]["material_maps"]=True
        for i,t in enumerate(variant["timelines"]):
            if t["id"] in cubes or t["id"] in cube_clone_ids:
                t["texture_blur"]=(mode=="switch" and (i//4)%2==1)
                t["texture_filtering"]=(mode!="switch" or (i//4)%3!=1)
        path=scene/f"{mode}.miproject"
        path.write_text(json.dumps(variant,ensure_ascii=False),encoding="utf-8")
        open_scene(path)
        assert call("get_app_state")["timeline_count"]==len(dense["timelines"])
        canonical=Path(call("project_action",action="save")["path"])
        persisted=json.loads(canonical.read_bytes())
        graphics=persisted["render"]["graphics"]
        assert graphics["texture_filtering"] is True and graphics["texture_filtering_level"]==(2 if mode=="switch" else 0),graphics
        assert persisted["render"]["materials"]["material_maps"] is True
        expected_flags={t["id"]:(t["texture_blur"],t["texture_filtering"]) for t in variant["timelines"]
                        if t["id"] in cubes or t["id"] in cube_clone_ids}
        actual_flags={t["id"]:(t["texture_blur"],t["texture_filtering"]) for t in persisted["timelines"]
                      if t["id"] in expected_flags}
        assert actual_flags==expected_flags
        call("camera_look_at",save_id=camera,pos=[0,-400,300],target=[0,155,8])
        call("set_playback",marker=0,playing=False)
        for renderer,render_pass,width,height in (("quick","combined",320,180),("standard","combined",320,180),
            ("realistic","combined",320,180),("realistic","material",320,180),("realistic","combined",960,540)):
            digest,report=study(mode,camera,renderer,render_pass,width,height)
            all_reports.append(report)
            key=(mode,renderer,render_pass,width,height)
            if key in expected:
                assert digest==expected[key],(key,digest,expected[key])
            expected[key]=digest
    assert seed.read_bytes()==original
    lifetime=[]
    for i in range(2):
        call("project_action",action="new",name=f"standalone-{i}",folder=str(root/f"standalone-{i}"))
        call("set_environment",ground_show=False,sky_clouds_show=False)
        cam=call("create_object",type="camera",name="camera")["save_id"]
        cube=call("create_object",type="cube",name="standalone")["save_id"]
        a,b=colors[i]
        sid=resource(png(root/f"standalone-{i}.png",4097,16,a,b))
        bind(cube,"texture",sid)
        call("camera_look_at",save_id=cam,pos=[0,-70,22],target=[0,0,0])
        digest,report=study(f"standalone lifetime {i}",cam,"standard")
        lifetime.append((digest,report))
    assert lifetime[0][0]!=lifetime[1][0]
    first=lifetime[0][1]["timed"][-1]["audit"]
    second=lifetime[1][1]["timed"][-1]["audit"]
    assert second["created"]>first["created"] and second["deleted"]>first["deleted"],(first,second)
    print(json.dumps({"lifetime_first":first,"lifetime_second":second},sort_keys=True),flush=True)
    all_reports.extend(x[1] for x in lifetime)
    queried=sum(s["audit"]["checked"] for report in all_reports for s in report["actual_state_audit"])
    repeated=sum(s["audit"]["repeat"] for report in all_reports for s in report["timed"])
    changed=sum(s["audit"]["changed"] for report in all_reports for s in report["timed"])
    assert changed>0,"no changed sampling tuple exercised"
    assert repeated==0 or queried>0,(repeated,queried)
    print(json.dumps({"actual_repeated_requests":repeated,"actual_state_checks":queried,"actual_changed_requests":changed}),flush=True)
print("native owned GL sampler parameter count and lifetime audit passed",flush=True)
