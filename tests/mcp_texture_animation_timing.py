import argparse
import json
import re
import struct
import tempfile
import time
import urllib.request
import uuid
import zipfile
import zlib
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--trace", type=Path, required=True)
args = parser.parse_args()
uri = f"http://127.0.0.1:{args.disposable_editor}/mcp"
rid = 0

def call(name, /, **values):
    global rid
    rid += 1
    request = urllib.request.Request(uri, json.dumps({"jsonrpc": "2.0", "id": rid,
        "method": "tools/call", "params": {"name": name, "arguments": values}}).encode(),
        {"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(request, timeout=120) as reply:
        response = json.load(reply)
    assert "error" not in response and not response["result"].get("isError", False), response
    return json.loads(response["result"]["content"][0]["text"])

def png_chunk(name, data):
    return struct.pack(">I",len(data)) + name + data + struct.pack(">I",zlib.crc32(name+data)&0xffffffff)

def texture():
    rows = b"".join(b"\0" + bytes((255,0,0,255) if y < 16 else (0,0,255,255))*16 for y in range(32))
    return b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR",struct.pack(">IIBBBBB",16,32,8,6,0,0,0)) + png_chunk(b"IDAT",zlib.compress(rows)) + png_chunk(b"IEND",b"")

def read_trace():
    return args.trace.read_text(encoding="utf-8", errors="replace")

with tempfile.TemporaryDirectory(prefix="minions-texture-timing-") as tmp:
    root = Path(tmp)
    call("project_action", action="new", name="texture timing", folder=str(root / "project"))
    trace_offset = len(read_trace())
    pack = root / ("texture-timing-" + uuid.uuid4().hex + ".zip")
    with zipfile.ZipFile(pack, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta", json.dumps({"pack":{"pack_format":15,"description":"original timing test"}}))
        for block, name, timing in [
            ("stone","weighted",{"frametime":6,"frames":[{"index":0,"time":2},1]}),
            ("dirt","equal",{"frametime":4,"frames":[0,{"index":1,"time":4}]}),
            ("sand","interpolated",{"frametime":6,"frames":[{"index":0,"time":2},1],"interpolate":True}),
        ]:
            archive.writestr(f"assets/minecraft/models/block/{block}.json", json.dumps(
                {"parent":"minecraft:block/cube_all","textures":{"all":f"minions_timing:block/{name}"}}))
            base=f"assets/minions_timing/textures/block/{name}.png"
            archive.writestr(base,texture())
            archive.writestr(base+".mcmeta",json.dumps({"animation":timing}))
    imported = call("import_asset",path=str(pack),type="pack")
    deadline = time.monotonic()+180
    samples = {}
    while time.monotonic()<deadline:
        entries=call("list_resources")["resources"]
        ready=any(r["save_id"]==imported["save_id"] and r["ready"] for r in entries)
        for name, f, r, g, b in re.findall(r"TEXTURE_TIMING (weighted|equal|interpolated) (\d+) (\d+) (\d+) (\d+)", read_trace()[trace_offset:]):
            samples[(name,int(f))] = (int(r),int(g),int(b))
        if ready and len(samples)==3*64:
            break
        time.sleep(.25)
    print("texture timing native samples", json.dumps({name:[samples.get((name,f)) for f in range(8)] for name in ("weighted","equal","interpolated")}),flush=True)
    assert len(samples)==3*64,(len(samples),samples)
    red, blue = (255,0,0),(0,0,255)
    assert [samples["equal",f] for f in range(64)]==[red if f%8<4 else blue for f in range(64)],"equal legacy schedule changed"
    assert [samples["weighted",f] for f in range(64)]==[red if f%8<2 else blue for f in range(64)],"heterogeneous frame time ignored"
    for f in range(64):
        step=f%8
        if step<2:
            expected=(255*(1-step/2),0,255*step/2)
        else:
            alpha=(step-2)/6
            expected=(255*alpha,0,255*(1-alpha))
        actual=samples["interpolated",f]
        assert all(abs(a-e)<=1 for a,e in zip(actual,expected)), (f,actual,expected)
    call("project_action",action="new",name="texture timing teardown")
    print("native texture animation atlas: weighted, equal and interpolated timing passed",flush=True)
