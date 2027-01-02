import argparse
import hashlib
import json
import struct
import time
import urllib.request
import zipfile
import zlib
from pathlib import Path

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
opts=parser.parse_args()
root=opts.output_directory.resolve()
root.mkdir(parents=True,exist_ok=True)
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid=0

def call(name, /, **args):
    global rid
    rid+=1
    request=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(request,timeout=120) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    return json.loads(result["content"][0]["text"])

def texture(h,blank=False):
    def chunk(kind,data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data)&0xffffffff)
    raw=b"".join(b"\0"+b"".join(bytes((0,0,0,0) if blank and y>=32 else ((x*3+y*7)%251+1,(x*11+y*5)%253+1,(x*13+y*17)%249+1,255))
                         for x in range(64)) for y in range(h))
    return b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",64,h,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(raw))+chunk(b"IEND",b"")

def ready(filename,sid,folder,path=None):
    deadline=time.monotonic()+120
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        rows=[r for r in resources if r["filename"]==filename and r["save_id"]==sid]
        if (app["assets_ready"] and not app["window_state"] and Path(app["project_folder"]).resolve()==folder
                and (path is None or Path(app["project_file"]).resolve()==path)
                and len(rows)==1 and rows[0]["ready"]):
            return
        time.sleep(.1)
    raise AssertionError(("native skin pack not ready",filename,sid,resources,app))

def probe(case,phase,sid,skin_id):
    label=case+"-"+phase
    path=root/(label+".json")
    request=root/(label+".request")
    assert not path.exists() and not request.exists()
    request.write_text("probe\n",encoding="utf-8")
    deadline=time.monotonic()+40
    while time.monotonic()<deadline:
        if path.exists():
            try: report=json.loads(path.read_text(encoding="utf-8"))
            except json.JSONDecodeError: pass
            else: break
        time.sleep(.1)
    else: raise AssertionError(("native skin map probe missing",label))
    assert report["save_id"]==sid and report["skin_id"]==skin_id and report["pack"]==case+".zip" and report["phase"]==phase,report
    images={k:(root/(label+"-"+k+".png")).read_bytes() for k in ("diffuse","material","normal","standalone","ordinary")}
    assert all(p.startswith(b"\x89PNG\r\n\x1a\n") for p in images.values())
    print("NATIVE_SKIN_MAP",json.dumps(report,sort_keys=True),flush=True)
    return report,images

reports={}
for case,h in (("legacy",32),("modern",64),("squareblank",64)):
    source=root/(case+".png")
    png=texture(h,case=="squareblank")
    source.write_bytes(png)
    pack=root/(case+".zip")
    with zipfile.ZipFile(pack,"w",compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta",json.dumps({"pack":{"pack_format":46,"description":"native skin map fixture"}}))
        for suffix in ("","_s","_n"):
            archive.writestr("assets/minecraft/textures/entity/player/wide/steve"+suffix+".png",png)
        archive.writestr("assets/minecraft/textures/entity/zombie/zombie.png",png)
    original=pack.read_bytes()
    folder=root/(case+"-project")
    assert not folder.exists()
    call("project_action",action="new",name=case,folder=str(folder))
    skin=call("import_asset",path=str(source),type="skin")
    skin_id=skin["save_id"]
    assert skin_id and skin["filename"]==source.name
    ready(source.name,skin_id,folder)
    seed=Path(call("project_action",action="save")["path"]).resolve()
    doc=json.loads(seed.read_bytes())
    skin_row=next(r for r in doc["resources"] if r["id"]==skin_id)
    skin_row["player_skin"]=True
    seed.write_text(json.dumps(doc),encoding="utf-8")
    assert call("project_action",action="open",path=str(seed))["loaded"]
    ready(source.name,skin_id,folder,seed)
    resource=call("import_asset",path=str(pack),type="pack")
    sid=resource["save_id"]
    assert sid and resource["filename"]==pack.name
    ready(pack.name,sid,folder)
    saved=Path(call("project_action",action="save")["path"]).resolve()
    original_scene=saved.read_bytes()
    assert (folder/pack.name).read_bytes()==original
    ready(source.name,skin_id,folder,saved)
    cold,cold_images=probe(case,"cold",sid,skin_id)
    assert not cold["cache"],cold
    assert call("project_action",action="open",path=str(saved))["loaded"]
    ready(pack.name,sid,folder,saved)
    ready(source.name,skin_id,folder,saved)
    reopened,reopened_images=probe(case,"reopen",sid,skin_id)
    assert {k:v for k,v in cold.items() if k not in ("phase","cache")}=={k:v for k,v in reopened.items() if k not in ("phase","cache")}
    assert cold_images==reopened_images
    assert saved.read_bytes()==original_scene and source.read_bytes()==png and pack.read_bytes()==original and (folder/pack.name).read_bytes()==original and (folder/source.name).read_bytes()==png
    reports[case]=cold
    print("NATIVE_SKIN_HASHES",json.dumps({k:hashlib.sha256(v).hexdigest() for k,v in cold_images.items()},sort_keys=True),flush=True)

def exact(report,kind,lower):
    got=report[kind]
    return got=={"width":64,"height":64,"mismatch":0,"lower_nonzero":lower,"lower_mismatch":0}

assert exact(reports["legacy"],"standalone",448),reports
assert all(exact(reports["modern"],k,2048) for k in ("diffuse","material","normal","standalone","ordinary")),reports
assert all(exact(reports["squareblank"],k,0) for k in ("diffuse","material","normal","ordinary")),reports
assert exact(reports["squareblank"],"standalone",448),reports
assert exact(reports["legacy"],"ordinary",0),reports
assert all(r["shared_pack_maps"] for r in reports.values()),reports
assert reports["modern"]["ordinary_shared_with_pack"] and reports["squareblank"]["ordinary_shared_with_pack"],reports
print("native legacy standalone and modern PBR skin positive controls exact",flush=True)
assert all(exact(reports["legacy"],k,448) for k in ("diffuse","material","normal")),reports
assert not reports["legacy"]["ordinary_shared_with_pack"],reports
print("native legacy pack skin maps preserve exact mirrored limbs and reopen",flush=True)
