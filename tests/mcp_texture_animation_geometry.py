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

def color(frame, quadrant):
    return (30+frame*50, 40+quadrant*50, 20+frame*20+quadrant*15)

def texture(columns, rows, frame_width, frame_height):
    width, height = columns*frame_width, rows*frame_height
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            frame=(y//frame_height)*columns+x//frame_width
            quadrant=2*int(y%frame_height>=frame_height//2)+int(x%frame_width>=frame_width//2)
            raw.extend((*color(frame,quadrant),255))
    return b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR",struct.pack(">IIBBBBB",width,height,8,6,0,0,0)) + png_chunk(b"IDAT",zlib.compress(raw)) + png_chunk(b"IEND",b"")

def read_trace():
    return args.trace.read_text(encoding="utf-8",errors="replace")

with tempfile.TemporaryDirectory(prefix="minions-texture-geometry-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="texture geometry",folder=str(root/"project"))
    offset=len(read_trace())
    pack=root/("texture-geometry-"+uuid.uuid4().hex+".zip")
    with zipfile.ZipFile(pack,"w",compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta",json.dumps({"pack":{"pack_format":15,"description":"original frame geometry test"}}))
        for block,name,dimensions,animation in [
            ("stone","legacy",(1,2,16,16),{"frametime":6,"frames":[{"index":0,"time":2},1]}),
            ("dirt","horizontal",(2,1,16,16),{"width":16,"height":16,"frametime":4,"frames":[1,0]}),
            ("sand","grid",(2,2,16,8),{"width":16,"height":8,"frametime":2,"interpolate":True,
                "frames":[{"index":2,"time":1},{"index":1,"time":3},3,0]}),
        ]:
            archive.writestr(f"assets/minecraft/models/block/{block}.json",json.dumps(
                {"parent":"minecraft:block/cube_all","textures":{"all":f"minions_geometry:block/{name}"}}))
            base=f"assets/minions_geometry/textures/block/{name}.png"
            archive.writestr(base,texture(*dimensions))
            archive.writestr(base+".mcmeta",json.dumps({"animation":animation}))
    imported=call("import_asset",path=str(pack),type="pack")
    deadline=time.monotonic()+180
    samples={}
    while time.monotonic()<deadline:
        entries=call("list_resources")["resources"]
        ready=any(r["save_id"]==imported["save_id"] and r["ready"] for r in entries)
        for name,f,q,r,g,b in re.findall(r"TEXTURE_GEOMETRY (legacy|horizontal|grid) (\d+) (\d+) (\d+) (\d+) (\d+)",read_trace()[offset:]):
            samples[(name,int(f),int(q))]=(int(r),int(g),int(b))
        if ready and len(samples)==3*64*4:
            break
        time.sleep(.25)
    print("texture geometry native samples",json.dumps({name:[[samples.get((name,f,q)) for q in range(4)] for f in range(8)] for name in ("legacy","horizontal","grid")}),flush=True)
    assert len(samples)==3*64*4,(len(samples),samples)
    for f in range(64):
        for q in range(4):
            assert samples["legacy",f,q]==color(0 if f%8<2 else 1,q),(f,q,samples["legacy",f,q])
    print("native legacy vertical weighted frame geometry passed",flush=True)
    for f in range(64):
        for q in range(4):
            assert samples["horizontal",f,q]==color(1 if f%8<4 else 0,q),(f,q,samples["horizontal",f,q])
    print("native reordered horizontal frame geometry passed",flush=True)
    sequence=[(2,1),(1,3),(3,2),(0,2)]
    for f in range(64):
        t=f%8
        for i,(frame,duration) in enumerate(sequence):
            if t<duration:
                following=sequence[(i+1)%len(sequence)][0]
                for q in range(4):
                    a,b=color(frame,q),color(following,q)
                    actual=samples["grid",f,q]
                    if t==0:
                        assert actual==a,(f,q,actual,a)
                    else:
                        expected=tuple(x+(y-x)*t/duration for x,y in zip(a,b))
                        assert all(abs(x-y)<=1 for x,y in zip(actual,expected)),(f,q,actual,expected)
                break
            t-=duration
    call("project_action",action="new",name="texture geometry teardown")
    print("native texture animation geometry: legacy, reordered horizontal, rectangular weighted grid and interpolation passed",flush=True)
