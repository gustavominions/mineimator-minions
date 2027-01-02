import argparse
import base64
import hashlib
import json
import math
import copy
import shutil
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
timeline_ids=[camera,hero,companion,key]

def snapshot():
    state=call("get_app_state")
    assert not state["project_changed"] and state["timeline_marker"]==7 and state["selected_save_ids"]==[companion]
    return state,call("list_timelines"),call("get_timelines",save_ids=timeline_ids,include_keyframes=True),call("get_environment"),project.read_bytes()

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

compare_cli=cli.with_name("compare_shots.py")

def collect(label,renderer,samples):
    directory=root/f"{renderer}-{label}"
    invoke(directory,camera,frames,renderer,samples,extra=tuple(v for name in passes for v in ("--render-pass",name)) +
           ("--meter-region","center","32","24","160","104"))
    manifest=json.loads((directory/"manifest.json").read_text(encoding="utf-8"))
    assert manifest["camera_save_id"]==camera and manifest["requested_frames"]==frames
    assert manifest["render_passes"]["requested"]==list(passes)
    decoded={}
    for i,(frame,row) in enumerate(zip(frames,manifest["render_passes"]["frames"])):
        assert row["frame"]==frame
        for name,record in zip(passes,row["passes"]):
            meta,png=native(renderer,samples,frame,name)
            assert record["pass"]==name and record["native"]==meta
            assert record["file"]==f"frame-{i+1:02}-{name}.png" and (directory/record["file"]).read_bytes()==png
            assert record["sha256"]==hashlib.sha256(png).hexdigest()
            decoded[frame,name]=[rgba for _,rgba in decode(png)]
    assert snapshot()==original
    return directory,decoded

def compare(a,b,extra=(),ok=True):
    result=subprocess.run([sys.executable,str(compare_cli),str(a/"manifest.json"),str(b/"manifest.json"),*extra],
                          capture_output=True,text=True,timeout=240)
    assert (result.returncode==0)==ok,(result.stdout,result.stderr)
    if ok:
        assert not result.stderr
        return json.loads(result.stdout)
    return result

before={}
for renderer,samples in (("standard",1),("realistic",2)):
    before[renderer]=collect("before",renderer,samples)
(root/"before.miproject").write_bytes(original[-1])
call("set_timeline_values",save_id=hero,frame=10,values={"POS_X":40})
call("set_playback",marker=7,playing=False)
call("select_timelines",save_ids=[companion])
saved=call("project_action",action="save")
assert saved["saved"] and Path(saved["path"])==project and project.read_bytes()!=original[-1]
original=snapshot()
(root/"after.miproject").write_bytes(original[-1])
for renderer,samples in (("standard",1),("realistic",2)):
    left,ap=before[renderer]
    right,bp=collect("after",renderer,samples)
    default=compare(left,right)
    assert default["camera_save_id"]==camera and default["requested_frames"]==frames
    assert default["frames"][0]["full"]["rgba_changed_pixels"]==0
    assert default["frames"][-1]["full"]["rgba_changed_pixels"]>0
    rows=[]
    for frame in frames:
        for name in passes:
            a,b=ap[frame,name],bp[frame,name]
            changed=[i for i,(x,y) in enumerate(zip(a,b)) if x!=y]
            bbox=([min(i%width for i in changed),min(i//width for i in changed),
                   max(i%width for i in changed)+1,max(i//width for i in changed)+1] if changed else None)
            rows.append({"frame":frame,"pass":name,"changed_pixels":len(changed),"changed_bbox":bbox,
                         "absolute_rgb_code_sum":[sum(abs(x[k]-y[k]) for x,y in zip(a,b)) for k in range(3)],
                         "alpha_changed_pixels":sum(x[3]!=y[3] for x,y in zip(a,b))})
    assert all(r["changed_pixels"]==0 for r in rows if r["frame"]==0)
    assert all(r["changed_pixels"]>0 for r in rows if r["frame"]==10)
    enhanced=compare(left,right,tuple(v for name in passes for v in ("--render-pass",name)))
    assert {k:v for k,v in enhanced.items() if k!="render_passes"}==default
    diagnostics=enhanced["render_passes"]
    assert diagnostics["requested"]==list(passes)
    for frame_row in diagnostics["frames"]:
        frame=frame_row["frame"]
        for actual,name in zip(frame_row["passes"],passes):
            assert actual["pass"]==name
            expected=next(r for r in rows if r["frame"]==frame and r["pass"]==name)
            for key_ in ("changed_pixels","changed_bbox","absolute_rgb_code_sum","alpha_changed_pixels"):
                assert actual["full"][key_]==expected[key_]
            assert actual["full"]["rect"]==[0,0,width,height] and actual["full"]["pixel_count"]==width*height
            assert actual["full"]["normalized_mean_absolute_rgb_code_delta"]==[v/(width*height*255) for v in expected["absolute_rgb_code_sum"]]
            roi=actual["meter_regions"][0]
            assert roi["name"]=="center" and roi["rect"]==[32,24,160,104]
            a,b=ap[frame,name],bp[frame,name]
            pixel_indices=[y*width+x for y in range(24,104) for x in range(32,160)]
            diffs=[i for i in pixel_indices if a[i]!=b[i]]
            assert roi["changed_pixels"]==len(diffs)
            assert roi["changed_bbox"]==([min(i%width for i in diffs),min(i//width for i in diffs),max(i%width for i in diffs)+1,max(i//width for i in diffs)+1] if diffs else None)
            assert roi["absolute_rgb_code_sum"]==[sum(abs(a[i][k]-b[i][k]) for i in pixel_indices) for k in range(3)]
            assert roi["normalized_mean_absolute_rgb_code_delta"]==[v/(len(pixel_indices)*255) for v in roi["absolute_rgb_code_sum"]]
            assert roi["alpha_changed_pixels"]==sum(a[i][3]!=b[i][3] for i in pixel_indices)
    if renderer=="standard":
        corrupt=root/"corrupt-copy"
        shutil.copytree(right,corrupt)
        image=corrupt/"frame-01-depth.png"
        data=image.read_bytes()
        image.write_bytes(b"corrupt")
        assert compare(left,corrupt)==default
        compare(left,corrupt,("--render-pass","depth"),ok=False)
        assert image.read_bytes()==b"corrupt"
        image.write_bytes(data)
        manifest=corrupt/"manifest.json"
        pristine=json.loads(manifest.read_text(encoding="utf-8"))
        for change in (
            lambda m:m["render_passes"]["frames"][0]["passes"][0]["native"].update(render_pass="normal"),
            lambda m:m["render_passes"]["frames"][0]["passes"][0]["native"].update(samples=2),
            lambda m:m["render_passes"]["frames"][0]["passes"][0].update(file="../standard-before/frame-01-depth.png"),
            lambda m:m["render_passes"]["frames"][0].update(frame=1),
            lambda m:m.pop("render_passes"),
        ):
            bad=copy.deepcopy(pristine);change(bad)
            manifest.write_text(json.dumps(bad),encoding="utf-8")
            assert compare(left,corrupt)==default
            compare(left,corrupt,("--render-pass","depth"),ok=False)
        manifest.write_text(json.dumps(pristine),encoding="utf-8")
        image.unlink()
        assert compare(left,corrupt)==default
        compare(left,corrupt,("--render-pass","depth"),ok=False)
        for extra in (("--render-pass","depth","--render-pass","depth"),("--render-pass","invalid"),("--render-pass","combined")):
            compare(left,right,extra,ok=False)
    report["cases"].append({"renderer":renderer,"rows":rows,"default":default,"selected":diagnostics})
    (root/"pass-compare.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("native pass comparison baseline",renderer,[(r["frame"],r["pass"],r["changed_pixels"]) for r in rows],flush=True)
    assert snapshot()==original
print("native pass comparison verified explicit diagnostics and unchanged legacy beauty",flush=True)
