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

parser = argparse.ArgumentParser(description="native planar mirror order")
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--output-directory", required=True, type=Path)
opts = parser.parse_args()
root = opts.output_directory.resolve()
root.mkdir(parents=True, exist_ok=True)
folder = root / "mirror-order-project"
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



def save():
    result = call("project_action", action="save")
    assert result["saved"], result
    path = Path(result["path"]).resolve()
    assert path.is_file() and path.is_relative_to(folder), path
    return path, path.read_bytes()


call("project_action",action="new",name="mirror-order",folder=str(folder))
ready()
call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,wind=False,
     sunlight_strength=0,sunlight_color="#000000",ambient_color="#ffffff",sky_color="#303030")
camera=obj("camera","camera",CAM_FOV=45)
call("camera_look_at",save_id=camera,pos=[0,-140,24],target=[0,40,24],frame=0)
panels=[obj("surface",f"mirror {i}",POS_X=x,POS_Y=40,POS_Z=24,ROT_Z=180,
            SCA_X=1.0,SCA_Z=2.0,RGB_MUL="#b0b0b0") for i,x in enumerate((-48,-24,0,24,48))]
call("set_playback",marker=0,playing=False)
call("select_timelines",save_ids=[panels[0]])
seed,seed_bytes=save()
doc=json.loads(seed_bytes)
for row in doc["timelines"]:
    if row["id"] in panels:
        row["backfaces"]=True
path=folder/"two-sided.miproject"
path.write_text(json.dumps(doc),encoding="utf-8")
assert call("project_action",action="open",path=str(path))["loaded"]
ready(path)
call("set_render_settings",planar_mirrors=True,shadows=False)
def per_panel(frame,off,areas):
    return [changed(off[1],frame[1],area) for area in areas]
def membership(counts,areas):
    assert all(n==0 or n>=len(area)*0.75 for n,area in zip(counts,areas)),(counts,[len(x) for x in areas])
    return [i for i,n in enumerate(counts) if n>0]
controls={}
for mode in modes:
    off=render(camera,mode,"off")
    areas=[]
    for i,panel in enumerate(panels):
        rgb(panel,"#f03010")
        marked=render(camera,mode,f"mask-{i}")
        rgb(panel,"#b0b0b0")
        area=interior(mask(off[1],marked[1]))
        assert len(area)>=100,(mode,i,len(area))
        assert not any(area & other for other in areas)
        areas.append(area)
    assert render(camera,mode,"off-restored")[0]==off[0]
    controls[mode]=(off,areas)
for panel in panels:
    mirror(panel,True,tint="#000000")
call("select_timelines",save_ids=[panels[0]])
before={mode:render(camera,mode,"before") for mode in modes}
call("select_timelines",save_ids=[])
before_source=save()[1]
members={mode:membership(per_panel(before[mode],*controls[mode]),controls[mode][1]) for mode in modes}
assert all(members[mode]==[0,1,2,3] for mode in modes),members
assert members["standard"]==members["realistic"],members
call("delete_timeline",save_id=panels[0])
deleted={mode:render(camera,mode,"deleted") for mode in modes}
for mode in modes:
    off,areas=controls[mode]
    # Deleted panel is absent; only the other four are tested here.
    counts=per_panel(deleted[mode],off,areas)
    assert all(counts[i]>=len(areas[i])*0.75 for i in range(1,5)),(mode,counts)
call("history_action",action="undo")
restored={mode:render(camera,mode,"undo") for mode in modes}
call("history_action",action="redo")
assert all(render(camera,mode,"redo")[0]==deleted[mode][0] for mode in modes)
call("history_action",action="undo")
assert all(render(camera,mode,"second-undo")[0]==restored[mode][0] for mode in modes)
call("select_timelines",save_ids=[])
_,after_source=save()
def scene_doc(data):
    doc=json.loads(data)
    rows=doc["timelines"]
    ids={}
    siblings={}
    for row in rows:
        sid,index,parent=row["id"],row["parent_tree_index"],row["parent"]
        assert isinstance(sid,str) and sid not in ids
        assert type(index) is int and index>=0
        assert index not in siblings.setdefault(parent,set())
        siblings[parent].add(index)
        ids[sid]=row
    assert all(indices==set(range(len(indices))) for indices in siblings.values())
    doc["timelines"]=ids
    return doc
left,right=scene_doc(before_source),scene_doc(after_source)
(root/"before.json").write_bytes(before_source)
(root/"after.json").write_bytes(after_source)

def work_eye(work):
    x,z,y=work["focus"]
    a,b=math.radians(work["angle_xy"]),math.radians(work["angle_z"])
    d=work["zoom"]
    return (x+d*math.cos(a)*math.cos(b), y-d*math.sin(a)*math.cos(b), z+d*math.sin(b))
def eye_bound(work):
    q=0.5e-5
    return math.sqrt(3)*(2*q+2*(abs(work["zoom"])+q)*math.radians(q))
before_work=left["project"].pop("work_camera")
after_work=right["project"].pop("work_camera")
x,y,z=call("get_timeline",save_id=panels[0])["world_pos"]
assert before_work["focus"]==after_work["focus"]==[x,z,y]
assert set(before_work)==set(after_work)=={"focus","angle_xy","angle_z","angle_look_xy","angle_look_z","roll","zoom"}
assert all(before_work[k]==after_work[k] for k in ("angle_look_xy","angle_look_z","roll"))
assert math.dist(work_eye(before_work),work_eye(after_work))<=eye_bound(before_work)+eye_bound(after_work)
assert json.dumps(left,sort_keys=True)==json.dumps(right,sort_keys=True),"authoritative scene changed on undo"
print("MIRROR_ORDER_SCENE",json.dumps({"scene_exact":True,"before_work":before_work,"after_work":after_work},sort_keys=True),flush=True)
assert save()[1]==after_source
assert seed.read_bytes()==seed_bytes
assert call("project_action",action="open",path=str(path))["loaded"]
ready(path)
reopened={mode:render(camera,mode,"reopened") for mode in modes}
_,reopened_source=save()
(root/"reopened.json").write_bytes(reopened_source)
reopened_doc=scene_doc(reopened_source)
assert reopened_doc["project"].pop("work_camera")==after_work
assert json.dumps(reopened_doc,sort_keys=True)==json.dumps(right,sort_keys=True)
reports=[]
for mode in modes:
    off,areas=controls[mode]
    a=per_panel(before[mode],off,areas)
    b=per_panel(restored[mode],off,areas)
    c=per_panel(reopened[mode],off,areas)
    r={"mode":mode,"visible_pixels":[len(x) for x in areas],"before":membership(a,areas),
       "undo":membership(b,areas),"reopened":membership(c,areas),
       "before_counts":a,"undo_counts":b,"reopen_counts":c,
       "undo_png_exact":before[mode][0]==restored[mode][0],
       "reopened_png_exact":before[mode][0]==reopened[mode][0],"scene_exact":True}
    print("MIRROR_ORDER",json.dumps(r,sort_keys=True),flush=True)
    reports.append(r)
(root/"report.json").write_text(json.dumps(reports,indent=2),encoding="utf-8")
print("native five visible mirrors and authoritative scene controls passed",flush=True)
assert all(r["undo_png_exact"] and r["reopened_png_exact"] and r["before"]==r["undo"]==r["reopened"] for r in reports),reports
print("native mirror selection stable across deletion undo and reopen",flush=True)

assert render(camera,"standard","before-hide")[0]==before["standard"][0]
call("set_timeline_values",save_id=panels[0],frame=0,values={"VISIBLE":False})
for mode in modes:
    hidden=render(camera,mode,"first-hidden")
    off,areas=controls[mode]
    counts=per_panel(hidden,off,areas)
    assert all(counts[i]>=len(areas[i])*0.75 for i in range(1,5)),(mode,counts)
call("set_timeline_values",save_id=panels[0],frame=0,values={"VISIBLE":True})
assert all(render(camera,mode,"first-visible-restored")[0]==before[mode][0] for mode in modes)
_,stable=save()
new_doc=json.loads(stable)
rows={row["id"]:row for row in new_doc["timelines"]}
rows[panels[0]]["parent_tree_index"],rows[panels[4]]["parent_tree_index"]=rows[panels[4]]["parent_tree_index"],rows[panels[0]]["parent_tree_index"]
reordered=folder/"reordered.miproject"
reordered.write_text(json.dumps(new_doc),encoding="utf-8")
assert call("project_action",action="open",path=str(reordered))["loaded"]
ready(reordered)
for mode in modes:
    reordered_frame=render(camera,mode,"reordered")
    off,areas=controls[mode]
    actual=membership(per_panel(reordered_frame,off,areas),areas)
    assert actual==[1,2,3,4],(mode,actual)
    print("MIRROR_ORDER_AUTHORED",mode,actual,flush=True)
_,reordered_saved=save()
assert json.dumps(scene_doc(reordered_saved),sort_keys=True)==json.dumps(scene_doc(json.dumps(new_doc).encode()),sort_keys=True)
assert path.read_bytes()==stable
assert call("project_action",action="open",path=str(path))["loaded"]
ready(path)
assert all(render(camera,mode,"authored-order-restored")[0]==before[mode][0] for mode in modes)
print("native mirror capture follows authored tree order and ignores hidden slots",flush=True)
