import argparse
import base64
import hashlib
import importlib.util
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native fixed display-space shot meter regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", type=Path, required=True)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=False)
cli = Path(__file__).resolve().parents[1] / "tools" / "review_shot.py"
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
width, height = 256, 144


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


from PIL import Image

spec=importlib.util.spec_from_file_location("review_shot",cli)
meter=importlib.util.module_from_spec(spec)
spec.loader.exec_module(meter)

NAMES=("red","green","blue","luma_rec709_code")
COUNTS=("transparent_pixels","partial_alpha_pixels","opaque_pixels","visible_pixels",
        "rgb_black_pixels","rgb_white_pixels","any_channel_zero_pixels","any_channel_255_pixels")


def decoded(png):
    return [pixel for _,pixel in decode(png)]


def oracle(png,rect):
    x0,y0,x1,y1=rect
    pixels=decoded(png)
    values=[pixels[y*width+x] for y in range(y0,y1) for x in range(x0,x1)]
    histogram={name:[0]*256 for name in NAMES}
    histogram.update(dict.fromkeys(COUNTS,0))
    codes=[]
    channels=[[],[],[]]
    for r,g,b,a in values:
        if not a:
            histogram["transparent_pixels"]+=1
            continue
        histogram["partial_alpha_pixels" if a<255 else "opaque_pixels"]+=1
        histogram["visible_pixels"]+=1
        histogram["rgb_black_pixels"]+=r==g==b==0
        histogram["rgb_white_pixels"]+=r==g==b==255
        histogram["any_channel_zero_pixels"]+=0 in (r,g,b)
        histogram["any_channel_255_pixels"]+=255 in (r,g,b)
        code=(2126*r+7152*g+722*b+5000)//10000
        codes.append(code)
        for name,v in zip(NAMES,(r,g,b,code)):
            histogram[name][v]+=1
        for channel,v in zip(channels,(r,g,b)):
            channel.append(v)
    ordered=sorted(codes)
    mean=lambda v:sum(v)/len(v) if v else None
    return {"tone_histogram":histogram,"mean_rgb_code":[mean(v) for v in channels],
            "mean_luma_rec709_code":mean(codes),
            "luma_percentile_code":{f"p{p}":ordered[math.ceil(len(ordered)*p/100)-1] if ordered else None
                                   for p in (10,50,90)}}


def region_args(regions):
    return [v for region in regions for v in ("--meter-region",region["name"],*map(str,region["rect"]))]


def invoke_without_site(out,camera,frames,extra=(),ok=True):
    args=[sys.executable,"-I","-S",str(cli),"--port",str(opts.disposable_editor),"--camera",camera,
          "--width",str(width),"--height",str(height),"--renderer","standard","--samples","1","--output",str(out)]
    for frame in frames:
        args.extend(("--frame",str(frame)))
    result=subprocess.run(args+list(extra),capture_output=True,text=True,timeout=240)
    assert (result.returncode==0)==ok,(args,result.stdout,result.stderr)
    if ok:
        assert Path(result.stdout.strip())==out/"manifest.json" and not result.stderr
    return result


assert call("get_app_state")["assets_ready"]
scene = root/"scene"
call("project_action",action="new",name="meter scene",folder=str(scene))
call("set_playback",marker=0,tempo=24,playing=False)
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#303030",sky_color="#101010")
for renderer in ("standard","realistic"):
    preset=call("get_render_capabilities",preset="performance.mirender")["candidate_preset"][renderer]
    assert preset["supports_renderer"],preset
    call("set_render_settings",preset="performance.mirender",renderer=renderer)
cap=call("get_render_capabilities")["selected_presets"]
assert cap["realistic"]["stored_settings"]["reflections"] is False,cap
assert call("configure_hdri_environment",indirect_lighting=False)["indirect_lighting"] is False
camera=call("create_object",type="camera",name="fixed meter camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=camera,frame=0,pos=[0,-90,12],target=[0,0,12])
panels=[]
lights=[]
for i,x in enumerate((-20,20)):
    panel=call("create_object",type="cube",name="matte meter panel "+str(i),
               values={"POS_X":x,"POS_Z":12,"SCA_X":1,"SCA_Y":.25,"SCA_Z":1,
                       "RGB_MUL":"#808080","ROUGHNESS":1})["save_id"]
    pivot=call("set_rotation_pivot",save_id=panel,position=[0,0,0],enabled=True)
    assert pivot["enabled"] and pivot["effective_position"]==[0,0,0],pivot
    light=call("create_object",type="point_light",name="isolated meter light "+str(i),
               values={"POS_X":x,"POS_Y":-15,"POS_Z":12,"LIGHT_RANGE":24,"LIGHT_STRENGTH":.2,
                       "LIGHT_COLOR":"#FFFFFF","LIGHT_SPECULAR_STRENGTH":0,"LIGHT_VOLUME_STRENGTH":0})["save_id"]
    call("set_light_shadows",targets=[{"save_id":light,"shadows":False}])
    assert not call("get_timeline",save_id=light)["casts_shadows"]
    panels.append(panel)
    lights.append(light)
call("add_keyframe",save_id=lights[0],frame=10,values={"LIGHT_STRENGTH":1.5,"TRANSITION":"linear"})
alpha=call("create_object",type="cube",name="transparent control",
           values={"POS_Y":8,"POS_Z":18,"SCA_X":.4,"SCA_Y":.4,"SCA_Z":.4,"ALPHA":.45,
                   "RGB_MUL":"#406080"})["save_id"]
call("set_rotation_pivot",save_id=alpha,position=[0,0,0],enabled=True)
call("set_playback",marker=7,playing=False)
call("select_timelines",save_ids=[panels[1]])
saved=call("project_action",action="save")
assert saved["saved"],saved
project=Path(saved["path"])
ids=[camera,*panels,*lights,alpha]

def snapshot():
    app=call("get_app_state")
    assert not app["project_changed"] and app["timeline_marker"]==7 and app["selected_save_ids"]==[panels[1]],app
    return app,call("list_timelines"),call("get_timelines",save_ids=ids,include_keyframes=True),project.read_bytes()

original=snapshot()
frames=[0,10]
framing=call("get_camera_framing",camera_save_id=camera,target_save_ids=panels,width=width,height=height)
regions=[{"name":"full","rect":[0,0,width,height]}]
for name,row in zip(("changing","neutral"),framing["targets"]):
    assert row["status"]=="in_frame" and row["safe80"],row
    x,y=[int(u*n) for u,n in zip(row["uv"],(width,height))]
    regions.append({"name":name,"rect":[x-6,y-6,x+6,y+6]})
regions.append({"name":"background","rect":[0,0,8,8]})
assert snapshot()==original
extra=region_args(regions)

def native_frame(frame,renderer,samples,transparent=False):
    raw=call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,width=width,height=height,
             renderer=renderer,samples=samples,remove_background=transparent,scopes=True,tone_histogram=True)
    meta=json.loads(raw["content"][0]["text"])
    png=base64.b64decode(raw["content"][1]["data"],validate=True)
    review_pixels(png,meta)
    return meta,png

def verify(directory,renderer,samples):
    invoke(directory,camera,frames,renderer,samples,extra=extra)
    manifest=json.loads((directory/"manifest.json").read_text(encoding="utf-8"))
    assert manifest["spot_meter"]["regions"]==regions and manifest["requested_frames"]==frames
    assert manifest["spot_meter"]["coordinates"]=="fixed frame pixels; top-left origin; half-open rectangles"
    assert manifest["spot_meter"]["verification"]=="decoded full frame histogram equals native tone_histogram"
    assert manifest["spot_meter"]["units"]=="8-bit display code values, not linear light, lux or exposure stops"
    assert manifest["spot_meter"]["alpha"]=="zero alpha excluded; partial alpha counted once, not weighted"
    assert sorted(p.name for p in directory.iterdir())==["frame-01.png","frame-02.png","manifest.json"]
    values=[]
    for f,row in zip(frames,manifest["frames"]):
        meta,png=native_frame(f,renderer,samples)
        assert meta==row["native"] and (directory/row["file"]).read_bytes()==png
        assert hashlib.sha256(png).hexdigest()==row["sha256"]
        expected=[region|oracle(png,region["rect"]) for region in regions]
        assert row["meter_regions"]==expected,(renderer,f,row["meter_regions"],expected)
        assert expected[0]["tone_histogram"]==meta["tone_histogram"]
        values.append({r["name"]:r for r in expected})
    a,b=values
    assert b["changing"]["mean_luma_rec709_code"]>a["changing"]["mean_luma_rec709_code"]+10,(renderer,a["changing"],b["changing"])
    assert a["neutral"]==b["neutral"],(renderer,a["neutral"],b["neutral"])
    assert a["background"]==b["background"],(renderer,a["background"],b["background"])
    assert a["full"]["tone_histogram"]!=b["full"]["tone_histogram"]
    for value in values:
        assert all(value[name]["tone_histogram"]["opaque_pixels"]==144 for name in ("changing","neutral"))
    assert snapshot()==original
    print("native display meter "+json.dumps({"renderer":renderer,
          "changing":[v["changing"]["mean_luma_rec709_code"] for v in values],
          "neutral":[v["neutral"]["mean_luma_rec709_code"] for v in values],
          "background":[v["background"]["mean_luma_rec709_code"] for v in values]}),flush=True)
    return manifest

measured_standard=verify(root/"standard-meter","standard",1)
measured_realistic=verify(root/"realistic-meter","realistic",2)

ordinary=root/"without-pillow-default"
invoke_without_site(ordinary,camera,frames)
base=json.loads((ordinary/"manifest.json").read_text(encoding="utf-8"))
assert "spot_meter" not in base and all("meter_regions" not in r for r in base["frames"])
stripped={k:v for k,v in measured_standard.items() if k!="spot_meter"}
stripped["frames"]=[{k:v for k,v in r.items() if k!="meter_regions"} for r in measured_standard["frames"]]
assert base==stripped
for row in base["frames"]:
    assert (ordinary/row["file"]).read_bytes()==(root/"standard-meter"/row["file"]).read_bytes()
missing=root/"without-pillow-meter"
failure=invoke_without_site(missing,camera,frames,extra=extra,ok=False)
assert not missing.exists() and "meter regions require Pillow" in failure.stderr
assert snapshot()==original

invalid=(
    ("duplicate-name",["--meter-region","x","0","0","8","8","--meter-region","x","8","8","16","16"]),
    ("duplicate-rect",["--meter-region","x","0","0","8","8","--meter-region","y","0","0","8","8"]),
    ("zero",["--meter-region","x","8","8","8","16"]),
    ("negative",["--meter-region","x","-1","0","8","8"]),
    ("fraction",["--meter-region","x","0.5","0","8","8"]),
    ("outside",["--meter-region","x","0","0",str(width+1),str(height)]),
    ("bad-name",["--meter-region","../x","0","0","8","8"]),
    ("many",[v for i in range(9) for v in ("--meter-region","x"+str(i),str(i),"0",str(i+1),"1")]),
    ("area",[v for i in range(5) for v in ("--meter-region","x"+str(i),str(i),"0",str(width),str(height))]),
)
for label,args in invalid:
    directory=root/("invalid-"+label)
    invoke(directory,camera,frames,extra=args,ok=False)
    assert not directory.exists() and snapshot()==original
occupied=root/"occupied-meter"
occupied.mkdir()
sentinel=occupied/"sentinel"
sentinel.write_bytes(b"untouched")
invoke(occupied,camera,frames,extra=extra,ok=False)
assert list(occupied.iterdir())==[sentinel] and sentinel.read_bytes()==b"untouched" and snapshot()==original

for renderer,samples in (("standard",1),("realistic",2)):
    meta,png=native_frame(0,renderer,samples,transparent=True)
    (root/(renderer+"-transparent.png")).write_bytes(png)
    pixels=decoded(png)
    alpha_regions=[{"name":"full","rect":[0,0,width,height]}]
    for name,predicate in (("zero",lambda a:a==0),("partial",lambda a:0<a<255),("opaque",lambda a:a==255)):
        index=next((i for i,p in enumerate(pixels) if predicate(p[3])),None)
        assert index is not None,(renderer,name,meta["tone_histogram"])
        x,y=index%width,index//width
        alpha_regions.append({"name":name,"rect":[x,y,x+1,y+1]})
    native_meter=meter.meter_frame(png,meta,alpha_regions,Image)
    expected=[region|oracle(png,region["rect"]) for region in alpha_regions]
    assert native_meter==expected and native_meter[0]["tone_histogram"]==meta["tone_histogram"]
    assert native_meter[1]["tone_histogram"]["transparent_pixels"]==1 and native_meter[1]["mean_rgb_code"]==[None,None,None]
    assert native_meter[1]["mean_luma_rec709_code"] is None
    assert native_meter[1]["luma_percentile_code"]=={"p10":None,"p50":None,"p90":None}
    assert native_meter[2]["tone_histogram"]["partial_alpha_pixels"]==1 and native_meter[2]["tone_histogram"]["visible_pixels"]==1
    assert native_meter[3]["tone_histogram"]["opaque_pixels"]==1
    (root/(renderer+"-alpha-meter.json")).write_text(json.dumps(native_meter,indent=2)+"\n")
    assert snapshot()==original
    print("native display meter alpha "+json.dumps({"renderer":renderer,"counts":{k:meta["tone_histogram"][k]
           for k in ("transparent_pixels","partial_alpha_pixels","opaque_pixels")}}),flush=True)

assert call("project_action",action="open",path=str(project))["loaded"]
call("set_playback",marker=7,playing=False)
call("select_timelines",save_ids=[panels[1]])
assert project.read_bytes()==original[3]
original=snapshot()
for renderer,samples,measured in (("standard",1,measured_standard),("realistic",2,measured_realistic)):
    after=verify(root/(renderer+"-reopened-meter"),renderer,samples)
    prior=json.loads(json.dumps(measured))
    current=json.loads(json.dumps(after))
    prior["shot_context"]["camera"].pop("id",None)
    current["shot_context"]["camera"].pop("id",None)
    assert current==prior
compare_cli=cli.with_name("compare_shots.py")
compare_tests=compare_cli.parents[1]/"tests"/"test_compare_shots.py"
units=subprocess.run([sys.executable,str(compare_tests)],capture_output=True,text=True,timeout=90)
assert units.returncode==0,(units.stdout,units.stderr)
comparison_inputs={}
for renderer in ("standard","realistic"):
    paths=[root/(renderer+"-meter"),root/(renderer+"-reopened-meter")]
    for directory in paths:
        comparison_inputs.update({p:p.read_bytes() for p in directory.iterdir()})
    compared=subprocess.run([sys.executable,str(compare_cli),*(str(d/"manifest.json") for d in paths)],
                            capture_output=True,text=True,timeout=90)
    assert compared.returncode==0 and not compared.stderr,(compared.stdout,compared.stderr)
    report=json.loads(compared.stdout)
    assert report["camera_save_id"]==camera and report["requested_frames"]==frames
    for frame in report["frames"]:
        assert [r["name"] for r in frame["meter_regions"]]==[r["name"] for r in regions]
        for metric in [frame["full"],*frame["meter_regions"]]:
            assert metric["rgba_changed_pixels"]==metric["alpha_changed_pixels"]==metric["new_any_channel_255_pixels"]==0
            assert metric["delta_mean_luma_rec709_code"]==0
    (root/(renderer+"-comparison.json")).write_text(compared.stdout,encoding="utf-8")
mismatch=subprocess.run([sys.executable,str(compare_cli),str(root/"standard-meter"/"manifest.json"),
                         str(root/"realistic-meter"/"manifest.json")],capture_output=True,text=True,timeout=90)
assert mismatch.returncode!=0 and not mismatch.stdout and "render settings" in mismatch.stderr,mismatch
assert all(path.read_bytes()==data for path,data in comparison_inputs.items()) and snapshot()==original
print("native offline shot comparison exact repeat, mismatch refusal and original inputs verified",flush=True)
print("native fixed-region display metering exact scope, light isolation, alpha and reopen verified",flush=True)

sheet_cli=cli.with_name("contact_sheet.py")
sheet_tests=sheet_cli.parents[1]/"tests"/"test_contact_sheet.py"
units=subprocess.run([sys.executable,str(sheet_tests)],capture_output=True,text=True,timeout=90)
assert units.returncode==0,(units.stdout,units.stderr)
for renderer,columns,measured in (("standard",2,measured_standard),("realistic",1,measured_realistic)):
    directory=root/(renderer+"-meter")
    manifest=directory/"manifest.json"
    sheets=[root/(renderer+"-contact-sheet.png"),root/(renderer+"-contact-sheet-repeat.png")]
    for output in sheets:
        result=subprocess.run([sys.executable,str(sheet_cli),str(manifest),"--output",str(output),"--columns",str(columns)],
                              capture_output=True,text=True,timeout=90)
        assert result.returncode==0 and not result.stderr,(result.stdout,result.stderr)
    assert sheets[0].read_bytes()==sheets[1].read_bytes()
    with Image.open(sheets[0]) as sheet:
        layout=json.loads(sheet.info["review_contact_sheet"])
        assert sheet.mode=="RGB" and sheet.format=="PNG"
        assert layout["camera_save_id"]==camera and layout["render"]==measured["render"]
        assert json.dumps(layout["requested_frames"],allow_nan=False)==json.dumps(measured["requested_frames"],allow_nan=False)
        assert layout["columns"]==columns and layout["rows"]==(len(frames)+columns-1)//columns
        assert layout["native_samples"]==measured["frames"][0]["native"]["samples"]
        for tile,row,frame in zip(layout["tiles"],measured["frames"],measured["requested_frames"]):
            assert json.dumps(tile["frame"],allow_nan=False)==json.dumps(frame,allow_nan=False)
            assert tile["label"]=="frame "+json.dumps(frame,allow_nan=False)
            x0,y0,x1,y1=tile["rect"]
            x,y,right,bottom=tile["image_rect"]
            assert (x1-x0,y1-y0)==(320,180) and (right-x,bottom-y)==(width,height)
            assert (x-x0,y-y0)==((320-width)//2,(180-height)//2)
            with Image.open(directory/row["file"]) as original_image:
                rgba=original_image.convert("RGBA")
                expected=Image.alpha_composite(Image.new("RGBA",rgba.size,(24,24,24,255)),rgba).convert("RGB")
                assert sheet.crop((x,y,right,bottom)).tobytes()==expected.tobytes()
            assert sheet.getpixel((x0,y0))==(24,24,24)
    original_sheet=sheets[0].read_bytes()
    refusal=subprocess.run([sys.executable,str(sheet_cli),str(manifest),"--output",str(sheets[0])],
                           capture_output=True,text=True,timeout=90)
    assert refusal.returncode!=0 and not refusal.stdout and sheets[0].read_bytes()==original_sheet
mixed=root/"mixed-contact-input"
mixed.mkdir()
mixed_report=json.loads(json.dumps(measured_standard))
mixed_report["frames"][1]=measured_realistic["frames"][1]
assert mixed_report["frames"][0]["native"]["samples"]!=mixed_report["frames"][1]["native"]["samples"]
(mixed/"manifest.json").write_text(json.dumps(mixed_report),encoding="utf-8")
(mixed/"frame-01.png").write_bytes((root/"standard-meter"/"frame-01.png").read_bytes())
(mixed/"frame-02.png").write_bytes((root/"realistic-meter"/"frame-02.png").read_bytes())
mixed_output=root/"mixed-contact-sheet.png"
refusal=subprocess.run([sys.executable,str(sheet_cli),str(mixed/"manifest.json"),"--output",str(mixed_output)],
                       capture_output=True,text=True,timeout=90)
assert refusal.returncode!=0 and not refusal.stdout and not mixed_output.exists() and "sample counts" in refusal.stderr,refusal
assert all(path.read_bytes()==data for path,data in comparison_inputs.items()) and snapshot()==original
print("native offline contact sheets exact unscaled tiles, labels, repeated bytes, mixed refusal and original state verified",flush=True)

temporal_cli=cli.with_name("compare_frames.py")
temporal_tests=temporal_cli.parents[1]/"tests"/"test_compare_frames.py"
units=subprocess.run([sys.executable,str(temporal_tests)],capture_output=True,text=True,timeout=90)
assert units.returncode==0,(units.stdout,units.stderr)

def temporal_report(directory,manifest,requested,name):
    args=[sys.executable,str(temporal_cli),str(directory/"manifest.json"),"--max-changed-fraction","0"]
    for region in requested:
        args.extend(("--region",region["name"],*map(str,region["rect"])))
    inputs={path:path.read_bytes() for path in directory.iterdir()}
    result=subprocess.run(args,capture_output=True,text=True,timeout=120)
    repeat=subprocess.run(args,capture_output=True,text=True,timeout=120)
    assert result.returncode==repeat.returncode==0 and not result.stderr and not repeat.stderr,(result.stderr,repeat.stderr)
    assert result.stdout==repeat.stdout
    report=json.loads(result.stdout)
    assert report["camera_save_id"]==manifest["camera_save_id"] and report["render"]==manifest["render"]
    assert json.dumps(report["requested_frames"],allow_nan=False)==json.dumps(manifest["requested_frames"],allow_nan=False)
    assert report["regions"]==requested and report["max_changed_fraction"]==0
    assert report["native_samples"]==manifest["frames"][0]["native"]["samples"]
    assert len(report["intervals"])==len(manifest["frames"])-1
    for index,interval in enumerate(report["intervals"]):
        frame_a,frame_b=manifest["requested_frames"][index:index+2]
        assert interval["from_label"]=="frame "+json.dumps(frame_a,allow_nan=False)
        assert interval["to_label"]=="frame "+json.dumps(frame_b,allow_nan=False)
        assert json.dumps([interval["from_frame"],interval["to_frame"]],allow_nan=False)==json.dumps([frame_a,frame_b],allow_nan=False)
        a_png,b_png=[inputs[directory/row["file"]] for row in manifest["frames"][index:index+2]]
        a,b=decoded(a_png),decoded(b_png)
        assert len(interval["regions"])==len(requested)
        for region,row in zip(requested,interval["regions"]):
            assert row["name"]==region["name"] and row["rect"]==region["rect"]
            x0,y0,x1,y1=region["rect"]
            pairs=[(a[y*width+x],b[y*width+x]) for y in range(y0,y1) for x in range(x0,x1)]
            visible=[(p,q) for p,q in pairs if p[3] and q[3]]
            changed=sum(p!=q and bool(p[3] or q[3]) for p,q in pairs)
            assert row["rgba_changed_pixels"]==sum(p!=q for p,q in pairs)
            assert row["visible_union_changed_pixels"]==changed
            assert row["alpha_changed_pixels"]==sum(p[3]!=q[3] for p,q in pairs)
            assert row["co_visible_pixels"]==len(visible)
            assert row["mean_absolute_rgb_code_delta_co_visible"]==[
                sum(abs(p[c]-q[c]) for p,q in visible)/len(visible) if visible else None for c in range(3)]
            assert row["mean_absolute_alpha_code_delta"]==sum(abs(p[3]-q[3]) for p,q in pairs)/len(pairs)
            before,after=oracle(a_png,region["rect"]),oracle(b_png,region["rect"])
            delta=lambda x,y:y-x if x is not None and y is not None else None
            assert row["delta_mean_rgb_code"]==[delta(x,y) for x,y in zip(before["mean_rgb_code"],after["mean_rgb_code"])]
            assert row["delta_mean_luma_rec709_code"]==delta(before["mean_luma_rec709_code"],after["mean_luma_rec709_code"])
            assert row["visible_union_changed_fraction"]==changed/len(pairs)
            assert row["above_changed_fraction_limit"]==bool(changed)
    assert {path:path.read_bytes() for path in directory.iterdir()}==inputs
    (root/(name+"-temporal-report.json")).write_text(result.stdout,encoding="utf-8")
    return report

for renderer,manifest in (("standard",measured_standard),("realistic",measured_realistic)):
    report=temporal_report(root/(renderer+"-meter"),manifest,regions,renderer+"-meter")
    rows={row["name"]:row for row in report["intervals"][0]["regions"]}
    assert rows["changing"]["above_changed_fraction_limit"] and rows["changing"]["visible_union_changed_pixels"]>0
    for name in ("neutral","background"):
        row=rows[name]
        assert not row["above_changed_fraction_limit"] and row["rgba_changed_pixels"]==row["alpha_changed_pixels"]==0
    assert snapshot()==original
assert all(path.read_bytes()==data for path,data in comparison_inputs.items())
print("native fixed-region temporal comparison exact stationary and lighting controls",flush=True)

call("project_action",action="new",name="temporal motion",folder=str(root/"temporal-motion-scene"))
call("set_playback",marker=0,tempo=24,playing=False)
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#606060",sky_color="#101010")
for renderer in ("standard","realistic"):
    call("set_render_settings",preset="performance.mirender",renderer=renderer)
assert call("configure_hdri_environment",indirect_lighting=False)["indirect_lighting"] is False
motion_camera=call("create_object",type="camera",name="fixed motion camera",values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=motion_camera,frame=0,pos=[0,-90,12],target=[0,0,12])
mover=call("create_object",type="cube",name="moving cube",
           values={"POS_X":-20,"POS_Z":12,"RGB_MUL":"#E04020","ROUGHNESS":1})["save_id"]
call("set_rotation_pivot",save_id=mover,position=[0,0,0],enabled=True)
call("add_keyframe",save_id=mover,frame=10,values={"POS_X":20,"TRANSITION":"linear"})
motion_frames=[0.0,5.0,10.0]
positions=[]
for frame in motion_frames:
    call("set_playback",marker=frame,playing=False)
    positions.append(call("get_timeline",save_id=mover)["world_pos"][0])
assert positions[0]==-20 and positions[2]==20 and -20<positions[1]<20,positions
call("set_playback",marker=7,playing=False)
call("select_timelines",save_ids=[mover])
motion_project=Path(call("project_action",action="save")["path"])
def motion_snapshot():
    app=call("get_app_state")
    assert not app["project_changed"] and app["timeline_marker"]==7 and app["selected_save_ids"]==[mover],app
    return app,call("list_timelines"),call("get_timelines",save_ids=[motion_camera,mover],include_keyframes=True),motion_project.read_bytes()
motion_original=motion_snapshot()
motion_regions=[{"name":"full","rect":[0,0,width,height]},{"name":"corner","rect":[0,0,8,8]}]
for renderer,samples in (("standard",1),("realistic",2)):
    folder=root/(renderer+"-motion-review")
    invoke(folder,motion_camera,motion_frames,renderer,samples)
    manifest=json.loads((folder/"manifest.json").read_text(encoding="utf-8"))
    normal=temporal_report(folder,manifest,motion_regions,renderer+"-motion")
    for interval in normal["intervals"]:
        a,b=interval["regions"]
        assert a["visible_union_changed_pixels"]>0 and a["above_changed_fraction_limit"]
        assert b["rgba_changed_pixels"]==0 and not b["above_changed_fraction_limit"]
    transparent=root/(renderer+"-motion-alpha-review")
    transparent.mkdir()
    rows=[]
    for index,frame in enumerate(motion_frames):
        response=call("render_camera_frame",raw=True,camera_save_id=motion_camera,frame=frame,width=width,height=height,
                      renderer=renderer,samples=samples,remove_background=True,scopes=True,tone_histogram=True)
        meta=json.loads(response["content"][0]["text"])
        png=base64.b64decode(response["content"][1]["data"],validate=True)
        review_pixels(png,meta)
        assert meta["tone_histogram"]["transparent_pixels"]>0 and meta["tone_histogram"]["visible_pixels"]>0
        filename=f"frame-{index+1:02}.png"
        (transparent/filename).write_bytes(png)
        rows.append({"file":filename,"sha256":hashlib.sha256(png).hexdigest(),"native":meta})
    transparent_manifest={"version":1,"camera_save_id":motion_camera,"requested_frames":motion_frames,
                          "render":{"width":width,"height":height,"renderer":renderer,"samples":samples},"frames":rows}
    (transparent/"manifest.json").write_text(json.dumps(transparent_manifest,allow_nan=False),encoding="utf-8")
    alpha_report=temporal_report(transparent,transparent_manifest,motion_regions,renderer+"-motion-alpha")
    for interval in alpha_report["intervals"]:
        a,b=interval["regions"]
        assert a["alpha_changed_pixels"]>0 and a["mean_absolute_alpha_code_delta"]>0 and a["above_changed_fraction_limit"]
        assert b["alpha_changed_pixels"]==b["visible_union_changed_pixels"]==0 and not b["above_changed_fraction_limit"]
    assert motion_snapshot()==motion_original and project.read_bytes()==original[3]
print("native adjacent-frame comparison exact motion and alpha controls, original projects unchanged",flush=True)

detail_cli=cli.with_name("inspect_detail.py")
units=subprocess.run([sys.executable,str(detail_cli.parents[1]/"tests"/"test_inspect_detail.py")],
                     capture_output=True,text=True,timeout=90)
assert units.returncode==0,(units.stdout,units.stderr)


def detail_oracle(png,rect):
    pixels=decoded(png)
    x0,y0,x1,y1=rect
    values={}
    for name,dx,dy in (("horizontal",1,0),("vertical",0,1)):
        pairs=[]
        for y in range(y0,y1-dy):
            for x in range(x0,x1-dx):
                a,b=pixels[y*width+x],pixels[(y+dy)*width+x+dx]
                if a[3] and b[3]:
                    code=lambda p:(2126*p[0]+7152*p[1]+722*p[2]+5000)//10000
                    pairs.append(abs(code(a)-code(b)))
        values[name]=pairs
    values["combined"]=values["horizontal"]+values["vertical"]
    return {name:{"pairs":len(v),"sum_absolute_luma_code_delta":sum(v),"sum_squared_luma_code_delta":sum(n*n for n in v),
                  "mean_absolute_luma_code_delta":sum(v)/len(v) if v else None,
                  "rms_luma_code_delta":math.sqrt(sum(n*n for n in v)/len(v)) if v else None}
            for name,v in values.items()}


def detail_report(directory,requested,name):
    args=[sys.executable,str(detail_cli),str(directory/"manifest.json")]
    for region in requested:
        args.extend(("--region",region["name"],*map(str,region["rect"])))
    inputs={p:p.read_bytes() for p in directory.iterdir()}
    manifest=json.loads(inputs[directory/"manifest.json"])
    result=subprocess.run(args,capture_output=True,text=True,timeout=90)
    repeat=subprocess.run(args,capture_output=True,text=True,timeout=90)
    assert result.returncode==repeat.returncode==0 and not result.stderr and not repeat.stderr,(result.stderr,repeat.stderr)
    assert result.stdout==repeat.stdout
    report=json.loads(result.stdout)
    assert report["camera_save_id"]==manifest["camera_save_id"] and report["render"]==manifest["render"]
    assert report["requested_frames"]==manifest["requested_frames"] and report["regions"]==requested
    assert report["native_samples"]==manifest["frames"][0]["native"]["samples"]
    assert len(report["frames"])==len(manifest["frames"])
    for row,record,frame in zip(report["frames"],manifest["frames"],manifest["requested_frames"]):
        png=inputs[directory/record["file"]]
        assert row["frame"]==frame and row["regions"]==[
            {**region,**detail_oracle(png,region["rect"])} for region in requested]
    assert {p:p.read_bytes() for p in directory.iterdir()}==inputs
    (root/(name+"-detail.json")).write_text(result.stdout,encoding="utf-8")
    return report


detail_regions=[{"name":"full","rect":[0,0,width,height]},
                {"name":"corner","rect":[0,0,8,8]},{"name":"single","rect":[0,0,1,1]}]
for renderer in ("standard","realistic"):
    ordinary=detail_report(root/(renderer+"-motion-review"),detail_regions,renderer+"-motion")
    transparent=detail_report(root/(renderer+"-motion-alpha-review"),detail_regions,renderer+"-alpha")
    for row,alpha_row in zip(ordinary["frames"],transparent["frames"]):
        opaque=row["regions"][0]["combined"]
        alpha=alpha_row["regions"][0]["combined"]
        assert opaque["pairs"]==(width-1)*height+width*(height-1)
        assert 0<alpha["pairs"]<opaque["pairs"]
        assert alpha_row["regions"][1]["combined"]["pairs"]==0
        assert alpha_row["regions"][1]["combined"]["rms_luma_code_delta"] is None
        assert row["regions"][2]["combined"]["pairs"]==0
    assert motion_snapshot()==motion_original
print("native display detail exact neighbor counts, alpha masking and unchanged inputs",flush=True)

call("project_action",action="new",name="detail focus",folder=str(root/"detail-focus-scene"))
call("set_playback",marker=0,tempo=24,playing=False)
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#C0C0C0",sky_color="#101010")
for renderer in ("standard","realistic"):
    call("set_render_settings",preset="performance.mirender",renderer=renderer)
assert call("configure_hdri_environment",indirect_lighting=False)["indirect_lighting"] is False
focus_camera=call("create_object",type="camera",name="detail camera",
                  values={"CAM_FOV":45})["save_id"]
call("camera_look_at",save_id=focus_camera,frame=0,pos=[-80,0,8],target=[0,0,8])
bars=[]
for name,x,y,scale in (("near",-36,-15.5,1),("far",20,35,100/44)):
    for i in range(-2,3):
        sid=call("create_object",type="cube",name=name+" bar "+str(i),
                 values={"POS_X":x,"POS_Y":y+i*2.3*scale,"POS_Z":8,
                         "SCA_X":.025,"SCA_Y":.10*scale,"SCA_Z":.68*scale,
                         "RGB_MUL":"#eeeeee" if i%2==0 else "#202020","ROUGHNESS":1})["save_id"]
        call("set_rotation_pivot",save_id=sid,position=[0,0,0],enabled=True)
        bars.append(sid)
effect=call("add_camera_effect",camera_save_id=focus_camera,effect="dof",
            values={"CAM_FX_DOF_DEPTH":44,"CAM_FX_DOF_RANGE":3,
                    "CAM_FX_DOF_FADE_SIZE":4,"CAM_FX_DOF_BLUR_SIZE":.08})["effect_save_id"]
call("add_keyframe",save_id=effect,frame=10,values={"CAM_FX_DOF_DEPTH":100,"CAM_FX_DOF_BLUR_SIZE":.08})
call("add_keyframe",save_id=effect,frame=20,values={"CAM_FX_DOF_BLUR_SIZE":0})
call("set_playback",marker=7,playing=False)
call("select_timelines",save_ids=[bars[0]])
focus_project=Path(call("project_action",action="save")["path"])
focus_ids=[focus_camera,effect,*bars]

def focus_snapshot():
    app=call("get_app_state")
    assert not app["project_changed"] and app["timeline_marker"]==7 and app["selected_save_ids"]==[bars[0]],app
    return app,call("list_timelines"),call("get_timelines",save_ids=focus_ids,include_keyframes=True),focus_project.read_bytes()

focus_original=focus_snapshot()
framing=call("get_camera_framing",camera_save_id=focus_camera,target_save_ids=bars,width=width,height=height)
print("native focus framing "+json.dumps(framing),flush=True)
assert framing["vertical_fov"]==45 and [row["save_id"] for row in framing["targets"]]==bars
assert call("get_timeline",save_id=focus_camera)["world_pos"]==[-80,0,8]
focus_regions=[]
projected=[]
for name,depth,targets in (("near",44,framing["targets"][:5]),("far",100,framing["targets"][5:])):
    assert all(row["status"]=="in_frame" and math.isclose(row["optical_depth"],depth,abs_tol=1e-7)
               for row in targets),targets
    points=[tuple(int(v*n) for v,n in zip(row["uv"],(width,height))) for row in targets]
    x,y=points[2]
    rect=[x-29,y-24,x+29,y+24]
    assert 0<=rect[0]<rect[2]<=width and 0<=rect[1]<rect[3]<=height,rect
    assert all(rect[0]+2<=px<rect[2]-2 and rect[1]+2<=py<rect[3]-2 for px,py in points),points
    assert len(set(points))==5
    projected.append(points)
    focus_regions.append({"name":name,"rect":rect})
assert max(focus_regions[0]["rect"][0],focus_regions[1]["rect"][0])>=min(focus_regions[0]["rect"][2],focus_regions[1]["rect"][2])
assert focus_snapshot()==focus_original
for renderer,samples in (("standard",1),("realistic",2)):
    sharp=call("render_camera_frame",raw=True,camera_save_id=focus_camera,frame=20,width=width,height=height,
               renderer=renderer,samples=samples,remove_background=True,scopes=True,tone_histogram=True)
    sharp_meta=json.loads(sharp["content"][0]["text"])
    sharp_png=base64.b64decode(sharp["content"][1]["data"],validate=True)
    review_pixels(sharp_png,sharp_meta)
    assert sharp_meta["tone_histogram"]["transparent_pixels"]>0
    (root/(renderer+"-focus-alpha.png")).write_bytes(sharp_png)
    sharp_pixels=decoded(sharp_png)
    for region,points in zip(focus_regions,projected):
        x0,y0,x1,y1=region["rect"]
        visible=sum(sharp_pixels[y*width+x][3]>0 for y in range(y0,y1) for x in range(x0,x1))
        assert visible>200,(renderer,region,visible)
        assert all(any(sharp_pixels[(py+dy)*width+px+dx][3]>0 for dy in range(-2,3) for dx in range(-2,3))
                   for px,py in points),(renderer,region,points)
    folder=root/(renderer+"-focus-detail")
    invoke(folder,focus_camera,[0,10,20],renderer,samples)
    report=detail_report(folder,focus_regions,renderer+"-focus")
    near=[row["regions"][0]["combined"]["rms_luma_code_delta"] for row in report["frames"]]
    far=[row["regions"][1]["combined"]["rms_luma_code_delta"] for row in report["frames"]]
    print("native focus display contrast "+json.dumps({"renderer":renderer,"near":near,"far":far}),flush=True)
    assert near[0]>near[1] and far[1]>far[0] and near[0]>0 and far[1]>0 and near[2]>0 and far[2]>0,(renderer,near,far)
    manifest=json.loads((folder/"manifest.json").read_text(encoding="utf-8"))
    for frame,row in zip((0,10,20),manifest["frames"]):
        raw=call("render_camera_frame",raw=True,camera_save_id=focus_camera,frame=frame,width=width,height=height,
                 renderer=renderer,samples=samples,scopes=True,tone_histogram=True)
        assert json.loads(raw["content"][0]["text"])==row["native"]
        assert base64.b64decode(raw["content"][1]["data"],validate=True)==(folder/row["file"]).read_bytes()
    assert focus_snapshot()==focus_original
assert project.read_bytes()==original[3] and motion_project.read_bytes()==motion_original[3]
print("native local display contrast follows controlled dof change, exact png and authored state preserved",flush=True)
