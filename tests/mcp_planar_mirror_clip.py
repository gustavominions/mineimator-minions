import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import time
import struct
import zlib
import urllib.request

parser = argparse.ArgumentParser(description="native planar mirror rendering")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "mirror-render-project"
assert not folder.exists(), folder
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    request = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}}).encode(),
        headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(request, timeout=120) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError", False), (name, args, result)
    return result if raw else json.loads(result["content"][0]["text"])


def ready(path=None):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        state = call("get_app_state")
        if (state["assets_ready"] and not state["window_state"]
                and Path(state["project_folder"]).resolve() == folder
                and (path is None or Path(state["project_file"]).resolve() == path)):
            return state
        time.sleep(0.1)
    raise AssertionError(("editor not ready", state))


def obj(kind, name, **values):
    args = {"values": values} if values else {}
    return call("create_object", type=kind, name=name, **args)["save_id"]


width, height = 240, 160
modes = ("standard", "realistic")

def decode(data):
    assert data.startswith(bytes.fromhex("89504e470d0a1a0a"))
    pos = 8
    payload = bytearray()
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos+8])
        chunk = data[pos+8:pos+8+n]
        assert zlib.crc32(kind+chunk) & 0xffffffff == int.from_bytes(data[pos+8+n:pos+12+n], "big")
        pos += n+12
        if kind == b"IHDR":
            w,h,depth,color,compression,filtering,interlace = struct.unpack(">IIBBBBB",chunk)
            assert (w,h,depth,compression,filtering,interlace) == (width,height,8,0,0,0) and color in (2,6)
        elif kind == b"IDAT":
            payload.extend(chunk)
        elif kind == b"IEND":
            break
    c = 4 if color == 6 else 3
    stride = width*c
    raw = zlib.decompress(payload)
    assert len(raw) == height*(stride+1)
    prev = bytearray(stride)
    rgb = bytearray()
    for y in range(height):
        method = raw[y*(stride+1)]
        assert method <= 4
        row = bytearray(raw[y*(stride+1)+1:(y+1)*(stride+1)])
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
        if c == 4:
            assert all(x==255 for x in row[3::4]), ("nonopaque beauty",y)
            for x in range(0,stride,4):
                rgb.extend(row[x:x+3])
        else:
            rgb.extend(row)
        prev = row
    assert len(rgb) == width*height*3
    return rgb



def render(camera, mode, label):
    result = call("render_camera_frame", raw=True, camera_save_id=camera, frame=0,
                  renderer=mode, width=width, height=height, samples=2)
    png = base64.b64decode(result["content"][1]["data"], validate=True)
    (root / f"{mode}-{label}.png").write_bytes(png)
    return png, decode(png)


def pixel_delta(a, b, i):
    return max(abs(a[3*i+j] - b[3*i+j]) for j in range(3))


def changed(a, b, mask, threshold=18):
    return sum(pixel_delta(a,b,i) >= threshold for i in mask)


def mask(a, b):
    return {i for i in range(width*height) if pixel_delta(a,b,i) >= 18}


def interior(points):
    return {i for i in points if i % width not in (0,width-1) and width <= i < width*(height-1)
            and all(i+d in points for d in (-1,1,-width,width))}


def rgb(sid, color):
    call("set_timeline_values", save_id=sid, frame=0, values={"RGB_MUL":color})


def mirror(sid, enabled, mix=1.0, tint="#ffffff"):
    row = call("set_planar_mirror", save_id=sid, enabled=enabled, mix=mix,
               roughness=0.0, tint=tint)
    assert row["planar_mirror"] == enabled, row


def swap(value):
    rgb(red, "#2040e0" if value else "#e02040")
    rgb(blue, "#e02040" if value else "#2040e0")


def save():
    result = call("project_action", action="save")
    assert result["saved"], result
    path = Path(result["path"]).resolve()
    assert path.is_file() and path.is_relative_to(folder), path
    return path, path.read_bytes()


call("project_action", action="new", name="mirror-render", folder=str(folder))
ready()
call("set_environment", ground_show=False, sky_clouds_show=False, fog_show=False, wind=False,
     sunlight_strength=0, sunlight_color="#000000", ambient_color="#ffffff", sky_color="#303030")
front = obj("camera", "front", CAM_FOV=45)
call("camera_look_at", save_id=front, pos=[0,-100,24],target=[15,40,24],frame=0)
oblique = obj("camera", "oblique", CAM_FOV=45)
call("camera_look_at", save_id=oblique, pos=[14,-110,36],target=[15,40,24],frame=0)
panel = obj("surface", "front mirror", POS_X=0,POS_Y=40,POS_Z=24,ROT_Z=180,SCA_X=3,SCA_Z=2,RGB_MUL="#b0b0b0")
second = obj("surface", "oblique mirror", POS_X=48,POS_Y=55,POS_Z=24,ROT_Z=160,SCA_X=2,SCA_Z=2,RGB_MUL="#b0b0b0")
red = obj("cube", "reflected red",POS_X=23,POS_Y=-30,POS_Z=20,SCA_X=0.65,SCA_Y=0.65,SCA_Z=0.65,RGB_MUL="#e02040")
blue = obj("cube", "reflected blue",POS_X=-23,POS_Y=-30,POS_Z=20,SCA_X=0.65,SCA_Y=0.65,SCA_Z=0.65,RGB_MUL="#2040e0")
call("set_playback", marker=0, playing=False)
call("select_timelines", save_ids=[red])
seed, seed_bytes = save()
doc = json.loads(seed_bytes)
for row in doc["timelines"]:
    if row["id"] in (panel,second):
        row["backfaces"] = True
project = folder / "two-sided.miproject"
assert not project.exists()
project.write_text(json.dumps(doc),encoding="utf-8")
assert call("project_action",action="open",path=str(project))["loaded"]
ready(project)
assert seed.read_bytes() == seed_bytes
call("select_timelines",save_ids=[red])
call("set_render_settings",planar_mirrors=True,shadows=False)

back = obj("cube", "behind mirror", POS_X=0,POS_Y=90,POS_Z=24,
           SCA_X=0.65,SCA_Y=0.65,SCA_Z=0.65,RGB_MUL="#e02040")
def visible(sid, state):
    call("set_timeline_values",save_id=sid,frame=0,values={"VISIBLE":state})

def switched(a,b,indices):
    return sum((a[3*i]>a[3*i+2]+12 and b[3*i+2]>b[3*i]+12)
        or (a[3*i+2]>a[3*i]+12 and b[3*i]>b[3*i+2]+12) for i in indices)

results=[]
for mode in modes:
    for label, cam in (("front",front),("oblique",oblique)):
        label += "-"
        visible(back,False)
        mirror(panel,False)
        off=render(cam,mode,label+"off")
        rgb(panel,"#10f010")
        tinted=render(cam,mode,label+"panel-visible")
        rgb(panel,"#b0b0b0")
        area=interior(mask(off[1],tinted[1]))
        assert len(area)>100,(mode,label,len(area))
        visible(back,True)
        rgb(back,"#e02040")
        direct_red=render(cam,mode,label+"off-red")
        rgb(back,"#2040e0")
        direct_blue=render(cam,mode,label+"off-blue")
        neutral={i for i in area if pixel_delta(off[1],direct_red[1],i)<=2
                 and pixel_delta(off[1],direct_blue[1],i)<=2}
        assert len(neutral)>100,(mode,label,len(neutral))
        visible(panel,False)
        exposed_blue=render(cam,mode,label+"exposed-blue")
        rgb(back,"#e02040")
        exposed_red=render(cam,mode,label+"exposed-red")
        exposed=switched(exposed_red[1],exposed_blue[1],neutral)
        assert exposed>=5,(mode,label,exposed)
        visible(panel,True)
        visible(back,False)
        mirror(panel,True)
        clean=render(cam,mode,label+"reflection-clean")
        swap(True)
        clean_swap=render(cam,mode,label+"reflection-clean-swap")
        swap(False)
        legitimate=switched(clean[1],clean_swap[1],neutral)
        assert legitimate>=5,(mode,label,legitimate)
        assert render(cam,mode,label+"reflection-restored")[0]==clean[0]
        visible(back,True)
        rgb(back,"#e02040")
        reflected_red=render(cam,mode,label+"reflection-behind-red")
        rgb(back,"#2040e0")
        reflected_blue=render(cam,mode,label+"reflection-behind-blue")
        visible(back,False)
        assert render(cam,mode,label+"reflection-final")[0]==clean[0]
        mirror(panel,False)
        assert render(cam,mode,label+"off-final")[0]==off[0]
        result={"mode":mode,"camera":label,"panel_pixels":len(area),"direct_neutral":len(neutral),
                "exposed_color_switched":exposed,"legitimate_reflected_switched":legitimate,
                "behind_reflected_switched":switched(reflected_red[1],reflected_blue[1],neutral),
                "behind_red_changed":changed(clean[1],reflected_red[1],neutral,2),
                "behind_blue_changed":changed(clean[1],reflected_blue[1],neutral,2),
                "behind_red_max":max(pixel_delta(clean[1],reflected_red[1],i) for i in neutral),
                "behind_blue_max":max(pixel_delta(clean[1],reflected_blue[1],i) for i in neutral),
                "off_sha256":hashlib.sha256(off[0]).hexdigest(),
                "clean_sha256":hashlib.sha256(clean[0]).hexdigest()}
        print("PLANAR_MIRROR_CLIP",json.dumps(result,sort_keys=True),flush=True)
        results.append(result)
call("set_timeline_values",save_id=back,frame=0,values={"POS_X":20,"POS_Y":40,
     "POS_Z":20,"SCA_X":0.25,"SCA_Y":4,"SCA_Z":0.5,"VISIBLE":False})
crossing=[]
for mode in modes:
    off=render(front,mode,"cross-off")
    rgb(panel,"#10f010")
    tinted=render(front,mode,"cross-panel-visible")
    rgb(panel,"#b0b0b0")
    area=interior(mask(off[1],tinted[1]))
    visible(back,True)
    rgb(back,"#e02040")
    off_red=render(front,mode,"cross-off-red")
    rgb(back,"#2040e0")
    off_blue=render(front,mode,"cross-off-blue")
    neutral={i for i in area if pixel_delta(off_red[1],off_blue[1],i)<=2
             and pixel_delta(off[1],off_red[1],i)<=2}
    assert len(neutral)>=100,(mode,len(neutral))
    mirror(panel,True)
    reflected_blue=render(front,mode,"cross-reflected-blue")
    rgb(back,"#e02040")
    reflected_red=render(front,mode,"cross-reflected-red")
    retained=switched(reflected_red[1],reflected_blue[1],neutral)
    visible(back,False)
    clean=render(front,mode,"cross-clean")
    mirror(panel,False)
    assert render(front,mode,"cross-off-restored")[0]==off[0]
    record={"mode":mode,"direct_neutral":len(neutral),"retained_color_switched":retained}
    crossing.append(record)
    print("PLANAR_MIRROR_CROSS",json.dumps(record,sort_keys=True),flush=True)
    assert retained>=5,("whole crossing object was lost or no reflection control",record)
(root/"cross-report.json").write_text(json.dumps(crossing,indent=2),encoding="utf-8")
(root/"clip-report.json").write_text(json.dumps(results,indent=2),encoding="utf-8")
print("native reflection clipping positive geometry and direct controls passed",flush=True)
for row in results:
    assert row["behind_red_max"]==row["behind_blue_max"]==0,("behind-plane object appeared in mirror",row)
print("native reflection excludes behind-plane geometry",flush=True)
