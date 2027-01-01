import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native shot review bundle regression")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", type=Path)
opts = parser.parse_args()
temporary = tempfile.TemporaryDirectory(prefix="minions-review-evidence-") if opts.output_directory is None else None
root = Path(temporary.name) if temporary is not None else opts.output_directory.resolve()
if temporary is None:
    root.mkdir(parents=True, exist_ok=False)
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
with tempfile.TemporaryDirectory(prefix="minions-shot-review-") as tmp:
    call("project_action",action="new",name="shot-review",folder=tmp)
    camera = call("create_object",type="camera",name="review camera",values={"CAM_FOV":45})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-140,32],target=[0,0,16],frame=0)
    hero = call("create_object",type="cube",name="moving subject",
                values={"POS_X":-14,"POS_Z":8,"RGB_MUL":"#e04a30"})["save_id"]
    companion = call("create_object",type="cube",name="fixed reference",
                     values={"POS_X":25,"POS_Y":14,"POS_Z":8,"RGB_MUL":"#3098d0"})["save_id"]
    key = call("create_object",type="point_light",name="changing light",
               values={"POS_X":-30,"POS_Y":-48,"POS_Z":52,"LIGHT_RANGE":180,"LIGHT_STRENGTH":0.2})["save_id"]
    call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
         sunlight_strength=0,sunlight_color="#000000",ambient_color="#505050",sky_color="#101010")
    call("add_keyframe",save_id=hero,frame=10,values={"POS_X":14})
    call("add_keyframe",save_id=key,frame=10,values={"LIGHT_STRENGTH":1.8})
    call("set_playback",marker=7,playing=False)
    call("select_timelines",save_ids=[companion])
    saved = call("project_action",action="save")
    assert saved["saved"]
    project = Path(saved["path"])
    ids = [camera,hero,companion,key]

    def snapshot():
        state = call("get_app_state")
        assert not state["project_changed"] and state["timeline_marker"] == 7 and state["selected_save_ids"] == [companion]
        return state,call("list_timelines"),call("get_timelines",save_ids=ids,include_keyframes=True),project.read_bytes()

    original = snapshot()
    frames = [0,5.5,10]
    context = call("get_shot_context",camera_save_id=camera,start_frame=0,end_frame=10)
    assert context["camera_source"] == "explicit" and context["camera"]["save_id"] == camera

    def verify_bundle(directory,renderer,samples):
        invoke(directory,camera,frames,renderer,samples)
        manifest = json.loads((directory/"manifest.json").read_text(encoding="utf-8"))
        assert manifest["version"] == 1 and manifest["project"] == "shot-review" and not manifest["project_changed"]
        assert manifest["camera_save_id"] == camera and manifest["requested_frames"] == frames
        assert manifest["render"] == dict(width=width,height=height,renderer=renderer,samples=samples)
        assert manifest["shot_context"] == context
        assert sorted(p.name for p in directory.iterdir()) == ["frame-01.png","frame-02.png","frame-03.png","manifest.json"]
        assert len(manifest["frames"]) == len(frames)
        digests = []
        histograms = []
        for i,(frame,row) in enumerate(zip(frames,manifest["frames"])):
            assert row["file"] == f"frame-{i+1:02}.png"
            native = call("render_camera_frame",raw=True,camera_save_id=camera,frame=frame,width=width,height=height,
                          renderer=renderer,samples=samples,scopes=True,tone_histogram=True)
            meta = json.loads(native["content"][0]["text"])
            png = base64.b64decode(native["content"][1]["data"],validate=True)
            assert row["native"] == meta and (directory/row["file"]).read_bytes() == png
            assert row["sha256"] == hashlib.sha256(png).hexdigest()
            review_pixels(png,meta)
            digests.append(row["sha256"])
            histograms.append(tuple(meta["tone_histogram"]["luma_rec709_code"]))
        assert len(set(digests)) == len(frames) and len(set(histograms)) == len(frames)
        assert snapshot() == original
        print("native review exact previews and scopes",renderer,json.dumps(digests),flush=True)
        return manifest

    standard = verify_bundle(root/"standard","standard",1)
    realistic = verify_bundle(root/"realistic","realistic",2)
    assert snapshot() == original

    for label,bad_camera,bad_frames,extra in (
        ("not-camera",hero,frames,()),("missing-camera","not-a-camera",frames,()),
        ("negative",camera,[-1,0],()),("duplicate",camera,[0,0],()),
        ("out-of-order",camera,[10,0],()),("nan",camera,[0,"NaN"],()),
        ("outside",camera,[0,original[0]["timeline_length"]+1],()),
        ("too-many",camera,range(17),()),("resolution",camera,frames,("--width","1281")),
        ("sample-count",camera,frames,("--samples","17")),
    ):
        out = root/label
        invoke(out,bad_camera,bad_frames,extra=extra,ok=False)
        assert not out.exists()
        assert snapshot() == original
    occupied = root/"occupied"
    occupied.mkdir()
    sentinel = occupied/"sentinel"
    sentinel.write_bytes(b"untouched")
    invoke(occupied,camera,frames,ok=False)
    assert list(occupied.iterdir()) == [sentinel] and sentinel.read_bytes() == b"untouched"
    invoke(sentinel,camera,frames,ok=False)
    assert sentinel.read_bytes() == b"untouched"
    link = root/"linked"
    link.symlink_to(occupied,target_is_directory=True)
    invoke(link,camera,frames,ok=False)
    assert list(occupied.iterdir()) == [sentinel] and sentinel.read_bytes() == b"untouched"
    link.unlink()
    assert snapshot() == original

    assert call("project_action",action="open",path=str(project))["loaded"]
    call("set_playback",marker=7,playing=False)
    call("select_timelines",save_ids=[companion])
    assert project.read_bytes() == original[3]
    original = snapshot()
    context = call("get_shot_context",camera_save_id=camera,start_frame=0,end_frame=10)
    reopened = verify_bundle(root/"reopened","standard",1)
    for a,b in zip(standard["frames"],reopened["frames"]):
        assert a == b
    print("native review bundle preserves exact previews scopes authored scene and rejects occupied outputs",flush=True)

if temporary is not None:
    temporary.cleanup()
