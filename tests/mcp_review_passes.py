import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native shot review bundle regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
parser.add_argument("--project-root", required=True, type=Path)
parser.add_argument("--revision", required=True)
parser.add_argument("--graphics", required=True)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=False)
opts.project_root.mkdir(parents=True, exist_ok=False)
cli = Path(__file__).resolve().parents[1] / "tools" / "review_shot.py"
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
width, height = 192, 128


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    request = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=180) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def decode(data):
    assert data.startswith(bytes.fromhex("89504e470d0a1a0a"))
    pos = 8
    compressed = bytearray()
    while pos < len(data):
        n, kind = struct.unpack_from(">I4s", data, pos)
        chunk = data[pos+8:pos+8+n]
        assert zlib.crc32(kind+chunk) & 0xffffffff == struct.unpack_from(">I", data, pos+8+n)[0]
        pos += n+12
        if kind == b"IHDR":
            w,h,depth,color,compression,filtering,interlace = struct.unpack(">IIBBBBB",chunk)
            assert (w,h,depth,compression,filtering,interlace) == (width,height,8,0,0,0) and color in (2,6)
        elif kind == b"IDAT":
            compressed.extend(chunk)
        elif kind == b"IEND":
            break
    c = 4 if color == 6 else 3
    stride = width*c
    data = zlib.decompress(compressed)
    assert len(data) == height*(stride+1)
    prev = bytearray(stride)
    for y in range(height):
        method = data[y*(stride+1)]
        assert method <= 4
        row = bytearray(data[y*(stride+1)+1:(y+1)*(stride+1)])
        for x in range(stride):
            if method == 0:
                break
            a = row[x-c] if x>=c else 0
            b = prev[x]
            d = prev[x-c] if x>=c else 0
            if method == 1:
                value = a
            elif method == 2:
                value = b
            elif method == 3:
                value = (a+b)//2
            else:
                p = a+b-d
                pa,pb,pd = abs(p-a),abs(p-b),abs(p-d)
                value = a if pa<=pb and pa<=pd else b if pb<=pd else d
            row[x] = (row[x]+value)&255
        for x in range(width):
            px = row[x*c:(x+1)*c]
            yield x,tuple(px) if c == 4 else (*px,255)
        prev = row


def review_pixels(png,meta):
    histogram = meta["tone_histogram"]
    bins = [[0]*256 for _ in range(4)]
    alpha = [0,0,0]
    luma = [0.0]*32
    count = [0]*32
    for x,(r,g,b,a) in decode(png):
        alpha[0 if a==0 else 2 if a==255 else 1] += 1
        if a:
            for channel,v in enumerate((r,g,b,(2126*r+7152*g+722*b+5000)//10000)):
                bins[channel][v] += 1
            c = x*32//width
            count[c] += 1
            luma[c] += (0.2126*r+0.7152*g+0.0722*b)/255
    assert [histogram[k] for k in ("transparent_pixels","partial_alpha_pixels","opaque_pixels")] == alpha
    assert histogram["visible_pixels"] == alpha[1]+alpha[2]
    assert [histogram[k] for k in ("red","green","blue","luma_rec709_code")] == bins
    for i,col in enumerate(meta["scopes"]["waveform"]):
        assert col["visible_pixels"] == count[i]
        assert math.isclose(col["mean_luma"],luma[i]/count[i] if count[i] else 0,rel_tol=0,abs_tol=1e-12)


def invoke(out,camera,frames,renderer="standard",samples=1,extra=(),ok=True):
    args = [sys.executable,str(cli),"--port",str(opts.disposable_editor),"--camera",camera,
            "--width",str(width),"--height",str(height),"--renderer",renderer,"--samples",str(samples),"--output",str(out)]
    for frame in frames:
        args.extend(("--frame",str(frame)))
    result = subprocess.run(args+list(extra),capture_output=True,text=True,timeout=240)
    assert (result.returncode == 0) == ok,(args,result.stdout,result.stderr)
    if ok:
        assert Path(result.stdout.strip()) == out/"manifest.json" and not result.stderr
    return result


assert call("get_app_state")["assets_ready"]
call("project_action",action="new",name="shot-pass-review",folder=str(opts.project_root))
camera = call("create_object",type="camera",name="review camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-140,48],target=[0,0,10],frame=0)
hero = call("create_object",type="cube",name="moving subject",values={"POS_X":-14,"POS_Z":8,"RGB_MUL":"#e04a30"})["save_id"]
companion = call("create_object",type="cube",name="fixed reference",values={"POS_X":25,"POS_Y":14,"POS_Z":8,"RGB_MUL":"#3098d0"})["save_id"]
key = call("create_object",type="point_light",name="changing light",values={"POS_X":-30,"POS_Y":-48,"POS_Z":52,"LIGHT_RANGE":180,"LIGHT_STRENGTH":1.8})["save_id"]
call("set_environment",ground_show=True,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#505050",sky_color="#101010")
call("set_render_settings",shadows=True,samples=2)
call("add_keyframe",save_id=hero,frame=10,values={"POS_X":14,"TRANSITION":"linear"})
call("set_playback",marker=7,playing=False)
call("select_timelines",save_ids=[companion])
saved=call("project_action",action="save")
assert saved["saved"]
project=Path(saved["path"])
ids=[camera,hero,companion,key]

def snapshot():
    state=call("get_app_state")
    assert not state["project_changed"] and state["timeline_marker"]==7 and state["selected_save_ids"]==[companion]
    return state,call("list_timelines"),call("get_timelines",save_ids=ids,include_keyframes=True),call("get_environment"),project.read_bytes()

original=snapshot()
frames=[0,5.5,10]
passes=("depth","normal","shadows")
report={"revision":opts.revision,"graphics":opts.graphics,"camera":camera,"frames":frames,"passes":passes,"cases":[]}
def native(renderer,samples,frame,render_pass=None):
    args=dict(camera_save_id=camera,frame=frame,width=width,height=height,renderer=renderer,samples=samples,scopes=True,tone_histogram=True)
    if render_pass is not None:args["render_pass"]=render_pass
    result=call("render_camera_frame",raw=True,**args)
    assert len(result["content"])==2 and result["content"][1]["type"]=="image" and result["content"][1]["mimeType"]=="image/png"
    meta=json.loads(result["content"][0]["text"])
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert meta["camera_save_id"]==camera and meta["frame"]==frame and (meta["width"],meta["height"])==(width,height)
    assert meta["bytes"]==len(png)
    assert meta.get("render_pass")==render_pass
    review_pixels(png,meta)
    assert snapshot()==original
    return meta,png

for renderer,samples in (("standard",1),("realistic",2)):
    plain=root/(renderer+"-default")
    invoke(plain,camera,frames,renderer,samples)
    manifest=json.loads((plain/"manifest.json").read_text(encoding="utf-8"))
    case={"renderer":renderer,"samples":samples,"frames":[]}
    pixels={name:[] for name in passes}
    for i,frame in enumerate(frames):
        meta,png=native(renderer,samples,frame)
        beauty=manifest["frames"][i]
        assert beauty["native"]==meta and (plain/beauty["file"]).read_bytes()==png
        row={"frame":frame,"passes":[],"beauty_sha256":hashlib.sha256(png).hexdigest()}
        for name in passes:
            pm,pp=native(renderer,samples,frame,name)
            pm2,pp2=native(renderer,samples,frame,name)
            assert pm2==pm and pp2==pp and pm["samples"]==meta["samples"]
            decoded=[rgba for _,rgba in decode(pp)]
            colors=len(set(decoded))
            assert colors>1,(renderer,name,frame,colors)
            pixels[name].append(decoded)
            file=f"{renderer}-{i+1:02}-{name}.png"
            (root/file).write_bytes(pp)
            row["passes"].append({"pass":name,"native":pm,"file":file,"sha256":hashlib.sha256(pp).hexdigest(),"distinct_rgba":colors})
        case["frames"].append(row)
    enhanced=root/(renderer+"-passes")
    invoke(enhanced,camera,frames,renderer,samples,extra=tuple(v for name in passes for v in ("--render-pass",name)))
    bundle=json.loads((enhanced/"manifest.json").read_text(encoding="utf-8"))
    assert {k:v for k,v in bundle.items() if k!="render_passes"}==manifest
    diagnostics=bundle["render_passes"]
    assert diagnostics["requested"]==list(passes)
    assert diagnostics["method"]=="separate native renders at the same explicit camera id, frame and requested render settings"
    assert diagnostics["encoding"]=="native display-encoded diagnostic pngs, not metric depth, linear lighting or simultaneous buffers"
    expected={"manifest.json"}
    for i,(reference,actual) in enumerate(zip(case["frames"],diagnostics["frames"])):
        assert actual["frame"]==reference["frame"]==frames[i]
        assert len(actual["passes"])==len(passes)
        beauty=manifest["frames"][i]["file"]
        expected.add(beauty)
        assert (enhanced/beauty).read_bytes()==(plain/beauty).read_bytes()
        for native_row,pass_row in zip(reference["passes"],actual["passes"]):
            name=native_row["pass"]
            filename=f"frame-{i+1:02}-{name}.png"
            expected.add(filename)
            assert pass_row=={"pass":name,"file":filename,"sha256":native_row["sha256"],"native":native_row["native"]}
            assert (enhanced/filename).read_bytes()==(root/native_row["file"]).read_bytes()
    assert len(diagnostics["frames"])==len(frames)
    assert {p.name for p in enhanced.iterdir()}==expected
    assert snapshot()==original
    case["changed_pixels"]={name:sum(a!=b for a,b in zip(pixels[name][0],pixels[name][-1])) for name in passes}
    assert all(v>0 for v in case["changed_pixels"].values()),case["changed_pixels"]
    report["cases"].append(case)
    (root/"pass-review.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("native pass review baseline",renderer,case["changed_pixels"],flush=True)
    assert snapshot()==original

for label,renderer,extra in (
    ("duplicate-pass","standard",("--render-pass","depth","--render-pass","depth")),
    ("unknown-pass","standard",("--render-pass","invalid")),
    ("combined-pass","standard",("--render-pass","combined")),
    ("quick-pass","quick",("--render-pass","normal")),
):
    rejected=root/label
    invoke(rejected,camera,frames,renderer,extra=extra,ok=False)
    assert not rejected.exists() and snapshot()==original
assert project.read_bytes()==original[-1]
(root/"source.miproject").write_bytes(original[-1])
print("native pass review verified exact read-only diagnostic bundle and default beauty",flush=True)
