import argparse
import json
import os
import re
import struct
import tempfile
import time
import urllib.request
import uuid
import zipfile
import zlib
from pathlib import Path
from PIL import Image

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",type=int,required=True)
parser.add_argument("--trace",type=Path,required=True)
parser.add_argument("--output",type=Path,required=True)
args=parser.parse_args()
uri=f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid=0

def call(name, /, **values):
    global rid
    rid+=1
    req=urllib.request.Request(uri,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":values}}).encode(),
        {"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=120) as response:
        result=json.load(response)
    assert "error" not in result and not result["result"].get("isError",False),result
    return json.loads(result["result"]["content"][0]["text"])

def chunk(name,data):
    return struct.pack(">I",len(data))+name+data+struct.pack(">I",zlib.crc32(name+data)&0xffffffff)

def png(base):
    raw=bytearray()
    for y in range(64):
        raw.append(0)
        for x in range(64):
            if base:
                raw.extend((120,30+x,40+y,255))
            else:
                raw.extend((0,220 if x<32 else 80,40 if y<32 else 160,255))
    return b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",64,64,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(raw))+chunk(b"IEND",b"")

def lines():
    return args.trace.read_text(encoding="utf-8",errors="replace")

def wait_report(filename,project,offset,cache=None):
    pat=re.compile(r"PACK_FORMAT_QA "+re.escape(filename)+r" (-?\d+) ([01]) (.+)")
    maskpat=re.compile(r"PACK_BANNER_MASK "+re.escape(filename)+r" ([01]) (.+)")
    until=time.monotonic()+180
    last=None
    while time.monotonic()<until:
        app=call("get_app_state")
        entries=call("list_resources")["resources"]
        trace=lines()[offset:]
        reports=list(pat.finditer(trace))
        masks=list(maskpat.finditer(trace))
        last=(app,entries,[(m.group(1),m.group(2),m.group(3)) for m in reports])
        if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve()==project.resolve() and \
            any(x["filename"]==filename and x["ready"] for x in entries) and reports and masks:
            m=reports[-1]
            actual_cache=int(m.group(2))
            output=args.output/(filename+("-warm.png" if actual_cache else "-cold.png"))
            if output.is_file():
                assert cache is None or actual_cache==cache,("unexpected native cache status",filename,cache,actual_cache,trace[-2000:])
                with Image.open(output) as image:
                    rgba=image.convert("RGBA")
                    assert rgba.size==(64,64),rgba.size
                    pixels=rgba.tobytes()
                return int(m.group(1)),int(masks[-1].group(1)),masks[-1].group(2),pixels,Path(m.group(3).strip()),actual_cache,output
        time.sleep(.25)
    raise AssertionError(("native pack format report/cache missing",filename,cache,last))

def cache_stamp(path):
    try:
        stat=path.stat()
        if stat.st_size>0:
            return stat.st_ino,stat.st_mtime_ns,stat.st_size
    except FileNotFoundError:
        pass
    return None

def wait_cache(path,previous=None):
    until=time.monotonic()+60
    while time.monotonic()<until:
        stamp=cache_stamp(path)
        if stamp is not None and stamp!=previous:
            return stamp
        time.sleep(.1)
    raise AssertionError(("native cache writer did not commit",str(path),previous,cache_stamp(path)))

def source_stamp(path):
    try:
        stat=path.stat()
        return str(path),stat.st_size,stat.st_mtime_ns//1000000
    except FileNotFoundError:
        return str(path),None,None

args.output.mkdir(parents=True,exist_ok=True)
with tempfile.TemporaryDirectory(prefix="minions-modern-pack-format-") as tmp:
    root=Path(tmp)
    outcomes={}
    for name,metadata,wanted in [
        ("legacy",{"pack_format":4},4),
        ("explicit",{"pack_format":69,"min_format":69,"max_format":69},69),
        ("scalar",{"min_format":69,"max_format":69},69),
        ("single",{"min_format":[69],"max_format":[69]},69),
        ("pair",{"min_format":[69,2],"max_format":[70,1]},69),
    ]:
        project=root/name
        call("project_action",action="new",name=name,folder=str(project))
        pack=root/("pack-format-qa-"+name+"-"+uuid.uuid4().hex+".zip")
        with zipfile.ZipFile(pack,"w",compression=zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("pack.mcmeta",json.dumps({"pack":{"description":"original banner format test",**metadata}}))
            archive.writestr("assets/minecraft/textures/entity/banner/banner_base.png",png(True))
            archive.writestr("assets/minecraft/textures/entity/banner/base.png",png(False))
        offset=len(lines())
        imported=call("import_asset",path=str(pack),type="pack")
        filename=imported["filename"]
        projectfile=project/(name+".miproject")
        cold=wait_report(filename,projectfile,offset,0)
        (args.output/(filename+"-initial.png")).write_bytes(cold[6].read_bytes())
        initial_cache=wait_cache(cold[4])
        shared=Path.home()/"Mine-imator"/"Packs"/filename
        print("native source before save",name,source_stamp(project/filename),source_stamp(shared),flush=True)
        saved=Path(call("project_action",action="save")["path"])
        assert (project/filename).read_bytes()==pack.read_bytes()
        print("native source after save",name,source_stamp(project/filename),source_stamp(shared),flush=True)
        call("project_action",action="new",name="pack format teardown")
        offset=len(lines())
        assert call("project_action",action="open",path=str(saved))["loaded"]
        reopened=wait_report(filename,saved,offset)
        assert reopened[:4]==cold[:4],(name,cold[:3],reopened[:3])
        (args.output/(filename+"-first-reopen.png")).write_bytes(reopened[6].read_bytes())
        print("native first reopen",name,"cache",reopened[5],flush=True)
        if reopened[5]==0:
            changed=re.findall(r"PACK_CACHE_QA_SOURCE "+re.escape(filename)+r" (-?\d+) (-?\d+) (-?\d+) (-?\d+)",lines()[offset:])
            assert len(changed)==1,(name,"unexpected first reopen cache miss",changed,lines()[offset:][-2000:])
            old_size,old_time,new_size,new_time=map(int,changed[0])
            assert old_size==new_size==pack.stat().st_size and old_time!=new_time,(name,changed)
            source_files=re.findall(r"PACK_CACHE_QA_FILE "+re.escape(filename)+r" (-?\d+) (-?\d+) (.+)",lines()[offset:])
            matches=[Path(path.strip()) for size,mtime,path in source_files if int(size)==new_size and int(mtime)==new_time]
            assert matches and all(path.resolve() in {(project/filename).resolve(),shared.resolve()} for path in matches),(name,source_files)
            assert any(source_stamp(path)[1:]==(new_size,new_time) for path in matches),(name,source_files)
            print("native cache refreshed after first save changed source timestamp",name,changed[0],flush=True)
            wait_cache(reopened[4],initial_cache)
            call("project_action",action="new",name="pack format teardown")
            offset=len(lines())
            assert call("project_action",action="open",path=str(saved))["loaded"]
            warm=wait_report(filename,saved,offset,1)
        else:
            warm=reopened
        assert warm[5]==1 and warm[:4]==cold[:4],(name,cold[:3],warm[:3],warm[5])
        print("native pack format roundtrip",name,"format",cold[0],"mask",cold[1],"pattern",cold[2],flush=True)
        outcomes[name]=(wanted,cold)
    legacy=outcomes["legacy"][1]
    explicit=outcomes["explicit"][1]
    assert legacy[:2]==(4,1) and explicit[:2]==(69,0),(legacy[:3],explicit[:3])
    assert legacy[3]!=explicit[3],"legacy and modern banner controls rendered identically"
    print("native legacy and explicit modern banner format controls passed",flush=True)
    for name in ("scalar","single","pair"):
        expected,actual=outcomes[name]
        assert actual[0]==expected and actual[1]==0,(name,actual[:3],expected)
        assert actual[3]==explicit[3],(name,"modern banner pixels differ")
    call("project_action",action="new",name="pack format teardown")
    print("modern pack metadata scalar, single and pair ranges, native banner pixels and warm cache passed",flush=True)
