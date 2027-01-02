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
call("project_action",action="new",name="transparent-shot-review",folder=str(opts.project_root))
camera=call("create_object",type="camera",name="review camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,pos=[0,-140,32],target=[0,0,16],frame=0)
opaque=call("create_object",type="cube",name="opaque subject",values={"POS_X":-22,"POS_Z":8,"RGB_MUL":"#e04a30"})["save_id"]
partial=call("create_object",type="cube",name="translucent subject",values={"POS_X":22,"POS_Z":8,"ALPHA":.5,"RGB_MUL":"#3098d0"})["save_id"]
call("set_timeline_values",save_id=partial,frame=0,values={"POS_X":22,"POS_Z":8,"ALPHA":.5,"TRANSITION":"linear"})
call("set_timeline_values",save_id=partial,frame=10,values={"POS_X":35,"POS_Z":8,"ALPHA":.5,"TRANSITION":"linear"})
key=call("create_object",type="point_light",name="light",values={"POS_X":-30,"POS_Y":-48,"POS_Z":52,"LIGHT_RANGE":180,"LIGHT_STRENGTH":1.8})["save_id"]
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#505050",sky_color="#101010")
call("set_render_settings",shadows=True,samples=2)
call("set_playback",marker=7,playing=False)
call("select_timelines",save_ids=[opaque])
saved=call("project_action",action="save")
assert saved["saved"]
project=Path(saved["path"])
timeline_ids=[camera,opaque,partial,key]
assert call("get_timeline",save_id=partial)["values"]["ALPHA"]==.5

def snapshot():
    state=call("get_app_state")
    assert not state["project_changed"] and state["timeline_marker"]==7 and state["selected_save_ids"]==[opaque]
    return state,call("list_timelines"),call("get_timelines",save_ids=timeline_ids,include_keyframes=True),call("get_environment"),project.read_bytes()

original=snapshot()
frames=[0,5.5,10]
report={"revision":opts.revision,"graphics":opts.graphics,"camera":camera,"frames":frames,"cases":[]}

def native(renderer,samples,frame,remove_background):
    args=dict(camera_save_id=camera,frame=frame,width=width,height=height,renderer=renderer,samples=samples,scopes=True,tone_histogram=True)
    if remove_background:args["remove_background"]=True
    result=call("render_camera_frame",raw=True,**args)
    assert len(result["content"])==2 and result["content"][1]["type"]=="image" and result["content"][1]["mimeType"]=="image/png"
    meta=json.loads(result["content"][0]["text"])
    png=base64.b64decode(result["content"][1]["data"],validate=True)
    assert meta["camera_save_id"]==camera and meta["frame"]==frame and (meta["width"],meta["height"])==(width,height)
    assert meta["bytes"]==len(png) and "render_pass" not in meta
    review_pixels(png,meta)
    assert snapshot()==original
    return meta,png

for renderer,samples in (("standard",1),("realistic",2)):
    plain=root/(renderer+"-default")
    invoke(plain,camera,frames,renderer,samples)
    manifest=json.loads((plain/"manifest.json").read_text(encoding="utf-8"))
    case={"renderer":renderer,"samples":samples,"frames":[]}
    alpha_maps=[]
    for i,frame in enumerate(frames):
        opaque_meta,opaque_png=native(renderer,samples,frame,False)
        row=manifest["frames"][i]
        assert row["native"]==opaque_meta and (plain/row["file"]).read_bytes()==opaque_png
        assert opaque_meta["tone_histogram"]["opaque_pixels"]==width*height
        transparent_meta,transparent_png=native(renderer,samples,frame,True)
        again_meta,again_png=native(renderer,samples,frame,True)
        assert transparent_meta==again_meta and transparent_png==again_png and transparent_meta["samples"]==opaque_meta["samples"]
        hist=transparent_meta["tone_histogram"]
        counts={k:hist[k] for k in ("transparent_pixels","partial_alpha_pixels","opaque_pixels")}
        assert all(v>0 for v in counts.values()),(renderer,frame,counts)
        pixels=[rgba for _,rgba in decode(transparent_png)]
        assert any(a==255 and (r or g or b) for r,g,b,a in pixels)
        assert any(0<a<255 and (r or g or b) for r,g,b,a in pixels)
        alpha_maps.append([pixel[3] for pixel in pixels])
        file=f"{renderer}-{i+1:02}-transparent.png"
        (root/file).write_bytes(transparent_png)
        case["frames"].append({"frame":frame,"file":file,"native":transparent_meta,"sha256":hashlib.sha256(transparent_png).hexdigest(),
                               "opaque_sha256":hashlib.sha256(opaque_png).hexdigest(),"alpha_counts":counts,
                               "requested_remove_background":True})
    transparent=root/(renderer+"-review")
    invoke(transparent,camera,frames,renderer,samples,extra=("--remove-background",))
    bundle=json.loads((transparent/"manifest.json").read_text(encoding="utf-8"))
    assert bundle["render"]=={**manifest["render"],"remove_background":True}
    assert {k:v for k,v in bundle.items() if k not in ("render","frames")}=={k:v for k,v in manifest.items() if k not in ("render","frames")}
    assert len(bundle["frames"])==len(frames)
    for i,(row,reference) in enumerate(zip(bundle["frames"],case["frames"])):
        assert row=={"file":f"frame-{i+1:02}.png","sha256":reference["sha256"],"native":reference["native"]}
        assert (transparent/row["file"]).read_bytes()==(root/reference["file"]).read_bytes()
    assert {p.name for p in transparent.iterdir()}=={"manifest.json",*(f"frame-{i+1:02}.png" for i in range(len(frames)))}
    def tool(script,args,ok=True):
        result=subprocess.run([sys.executable,str(cli.with_name(script)),*map(str,args)],capture_output=True,text=True,timeout=240)
        assert (result.returncode==0)==ok,(result.stdout,result.stderr)
        if ok:assert not result.stderr
        else:assert not result.stdout
        return result
    mismatch=tool("compare_shots.py",(plain/"manifest.json",transparent/"manifest.json"),False)
    assert "background removal differs" in mismatch.stderr
    identical=json.loads(tool("compare_shots.py",(transparent/"manifest.json",transparent/"manifest.json")).stdout)
    assert identical["render"]["remove_background"] is True and all(r["full"]["rgba_changed_pixels"]==0 for r in identical["frames"])
    temporal=json.loads(tool("compare_frames.py",(transparent/"manifest.json","--region","full","0","0",str(width),str(height))).stdout)
    assert temporal["render"]["remove_background"] is True and any(r["regions"][0]["alpha_changed_pixels"]>0 for r in temporal["intervals"])
    sheet=root/(renderer+"-transparent-sheet.png")
    tool("contact_sheet.py",(transparent/"manifest.json","--output",sheet))
    from PIL import Image
    with Image.open(sheet) as image:
        layout=json.loads(image.info["review_contact_sheet"])
        assert layout["render"]["remove_background"] is True
        for tile,row in zip(layout["tiles"],bundle["frames"]):
            with Image.open(transparent/row["file"]) as source:
                rgba=source.convert("RGBA")
                rgba.thumbnail((320,180),Image.Resampling.LANCZOS)
                expected=Image.alpha_composite(Image.new("RGBA",rgba.size,(24,24,24,255)),rgba).convert("RGB")
                assert image.crop(tuple(tile["image_rect"])).tobytes()==expected.tobytes()
    assert snapshot()==original
    case["alpha_changed_pixels"]=sum(a!=b for a,b in zip(alpha_maps[0],alpha_maps[-1]))
    assert case["alpha_changed_pixels"]>0
    report["cases"].append(case)
    (root/"transparent-review.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("native transparent review baseline",renderer,case["frames"][0]["alpha_counts"],case["alpha_changed_pixels"],flush=True)
    assert snapshot()==original

for label,renderer,extra in (
    ("transparent-aov","standard",("--remove-background","--render-pass","depth")),
    ("transparent-quick","quick",("--remove-background",)),
):
    missing=root/label
    invoke(missing,camera,frames,renderer,extra=extra,ok=False)
    assert not missing.exists() and snapshot()==original
(root/"source.miproject").write_bytes(original[-1])
print("native transparent review verified exact alpha bundle and background compatibility",flush=True)
