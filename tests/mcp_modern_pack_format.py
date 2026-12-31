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

def wait_report(filename, project, cache):
    pat=re.compile(r"PACK_FORMAT_QA "+re.escape(filename)+r" (-?\d+) ([01]) (.+)")
    maskpat=re.compile(r"PACK_BANNER_MASK "+re.escape(filename)+r" ([01]) (.+)")
    until=time.monotonic()+180
    last=None
    while time.monotonic()<until:
        app=call("get_app_state")
        entries=call("list_resources")["resources"]
        report=[m for m in pat.finditer(lines()) if int(m.group(2))==cache]
        masks=list(maskpat.finditer(lines()))
        last=(app,entries,[(m.group(1),m.group(2),m.group(3)) for m in report])
        if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve()==project.resolve() and \
            any(x["filename"]==filename and x["ready"] for x in entries) and report and masks:
            m=report[-1]
            output=args.output/(filename+("-warm.png" if cache else "-cold.png"))
            if output.is_file():
                with Image.open(output) as image:
                    rgba=image.convert("RGBA")
                    assert rgba.size==(64,64),rgba.size
                    pixels=rgba.tobytes()
                cachefile=Path(m.group(3).strip())
                if cache or (cachefile.is_file() and cachefile.stat().st_size>0):
                    return int(m.group(1)),int(masks[-1].group(1)),masks[-1].group(2),pixels
        time.sleep(.25)
    raise AssertionError(("native pack format report/cache missing",filename,cache,last))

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
        imported=call("import_asset",path=str(pack),type="pack")
        filename=imported["filename"]
        projectfile=project/(name+".miproject")
        cold=wait_report(filename,projectfile,0)
        saved=Path(call("project_action",action="save")["path"])
        assert (project/filename).read_bytes()==pack.read_bytes()
        call("project_action",action="new",name="pack format teardown")
        assert call("project_action",action="open",path=str(saved))["loaded"]
        warm=wait_report(filename,saved,1)
        assert warm==cold,(name,cold[:3],warm[:3])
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
