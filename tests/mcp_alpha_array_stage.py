import argparse
import json
from pathlib import Path
import struct
import time
import urllib.request
import zlib
parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--fixture-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.fixture_directory.resolve()
root.mkdir(parents=True, exist_ok=False)
rid = 0
def call(name, /, **args):
    global rid
    rid += 1
    req = urllib.request.Request(f"http://127.0.0.1:{opts.disposable_editor}/mcp",
        json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}}).encode(),
        {"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name, args, result)
    return json.loads(result["content"][0]["text"])
def png(path, n):
    w, h = 256, 256
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            a = 255 if ((x//12+y//12+n)%3 != 0 and 6<x<250 and 6<y<250) else ((x*3+y+n*19)%255)
            rows.extend(((x+n*20)%256, (y+n*31)%256, (x^y^n)%256, a))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR", struct.pack(">IIBBBBB",w,h,8,6,0,0,0))+
                     chunk(b"IDAT", zlib.compress(rows))+chunk(b"IEND", b""))
assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="alpha-native",folder=str(root/"project"))
camera=call("create_object",type="camera",name="alpha camera")["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-620,144],target=[0,0,80])
for i in range(16):
    call("create_object",type="text",name=f"alpha text {i}",
         text=f"ALPHA {i:02} geometry\nmultiline glyphs, 0123456789\ntext extrusion test",
         values={"POS_X":(i%4-1.5)*100,"POS_Z":(i//4)*42+20,"SCA_X":.25,"SCA_Y":.25,"SCA_Z":.25})
for i in range(12):
    file=root/f"item-{i}.png"
    png(file,i)
    imported=call("import_asset",path=str(file),type="texture")
    deadline=time.monotonic()+90
    while time.monotonic()<deadline:
        rows=[r for r in call("list_resources")["resources"] if r["filename"]==imported["filename"]]
        if len(rows)==1 and rows[0]["ready"]: break
        time.sleep(.1)
    else: raise AssertionError(("texture not ready",imported))
    call("create_object",type="item",name=f"alpha item {i}",
         values={"POS_X":(i%6-2.5)*54,"POS_Z":(i//6)*35+10,"POS_Y":-20,
                 "TEXTURE_OBJ":rows[0]["save_id"],"SCA_X":2,"SCA_Y":2,"SCA_Z":2})
call("set_environment",sky_clouds_show=False,ground_show=False,fog_show=False,sunlight_strength=1)
call("set_playback",marker=0,playing=False)
saved=call("project_action",action="save")
assert Path(saved["path"]).resolve()==(root/"project/alpha-native.miproject").resolve(),saved
print("native alpha text and item fixture authored",flush=True)
