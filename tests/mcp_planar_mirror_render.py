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

results = []
for mode in modes:
    for label,cam in (("front",front),("oblique",oblique)):
        off = render(cam,mode,label+"-off")
        rgb(panel,"#f03010")
        first_visible = render(cam,mode,label+"-front-visible")
        rgb(panel,"#b0b0b0")
        rgb(second,"#10b030")
        second_visible = render(cam,mode,label+"-oblique-visible")
        rgb(second,"#b0b0b0")
        assert render(cam,mode,label+"-off-restored")[0] == off[0], (label,mode,"base restore")
        first_mask = interior(mask(off[1],first_visible[1]))
        second_mask = interior(mask(off[1],second_visible[1]))
        assert len(first_mask) >= 100 and len(second_mask) >= 100 and not first_mask & second_mask, (label,mode,len(first_mask),len(second_mask))
        swap(True)
        off_swap = render(cam,mode,label+"-off-swap")
        swap(False)
        unaffected = {i for i in first_mask if pixel_delta(off[1],off_swap[1],i) <= 2}
        assert len(unaffected) >= 100, (label,mode,len(unaffected))
        mirror(panel,True,mix=0.0)
        zero = render(cam,mode,label+"-zero")
        mirror(panel,True)
        reflected = render(cam,mode,label+"-white")
        swap(True)
        reflected_swap = render(cam,mode,label+"-white-swap")
        swap(False)
        assert render(cam,mode,label+"-white-restored")[0] == reflected[0], (label,mode,"white restore")
        mirror(panel,True,tint="#000000")
        first_black = render(cam,mode,label+"-front-black")
        mirror(panel,False)
        mirror(second,True,tint="#000000")
        second_black = render(cam,mode,label+"-oblique-black")
        mirror(panel,True,tint="#000000")
        both_black = render(cam,mode,label+"-both-black")
        call("set_render_settings",planar_mirrors=False)
        global_off = render(cam,mode,label+"-global-off")
        call("set_render_settings",planar_mirrors=True)
        mirror(panel,False)
        mirror(second,False)
        off_restored = render(cam,mode,label+"-both-disabled")
        color_changed = changed(reflected[1],reflected_swap[1],unaffected)
        color_switched = sum(
            (reflected[1][3*i] > reflected[1][3*i+2]+12 and
             reflected_swap[1][3*i+2] > reflected_swap[1][3*i]+12) or
            (reflected[1][3*i+2] > reflected[1][3*i]+12 and
             reflected_swap[1][3*i] > reflected_swap[1][3*i+2]+12)
            for i in unaffected)
        record = {"mode":mode,"camera":label,"visible_front":len(first_mask),"visible_oblique":len(second_mask),
                  "reflected_color_changed":color_changed,"reflected_color_switched":color_switched,
                  "front_black":changed(off[1],first_black[1],first_mask),
                  "oblique_black":changed(off[1],second_black[1],second_mask),
                  "front_independent":changed(first_black[1],both_black[1],first_mask,2),
                  "oblique_independent":changed(second_black[1],both_black[1],second_mask,2),
                  "zero_exact":zero[0]==off[0],"global_off_exact":global_off[0]==off[0],
                  "disabled_exact":off_restored[0]==off[0],
                  "off_sha256":hashlib.sha256(off[0]).hexdigest()}
        print("PLANAR_MIRROR_RENDER",json.dumps(record,sort_keys=True),flush=True)
        results.append(record)

def document_difference(a,b,path=""):
    if type(a) is not type(b):
        return [[path,type(a).__name__,type(b).__name__]]
    if isinstance(a,dict):
        out=[]
        for key in sorted(a.keys() | b.keys()):
            if key not in a or key not in b:
                out.append([path+"/"+key,a.get(key,"<missing>"),b.get(key,"<missing>")])
            else:
                out.extend(document_difference(a[key],b[key],path+"/"+key))
        return out
    if isinstance(a,list):
        if len(a)!=len(b):
            return [[path+"/length",len(a),len(b)]]
        return [row for i,(x,y) in enumerate(zip(a,b)) for row in document_difference(x,y,path+"/"+str(i))]
    return [[path,a,b]] if a!=b else []

mirror(panel,True)
mirror(second,True,tint="#000000")
call("select_timelines",save_ids=[blue])
before = {mode:render(front,mode,"saved-before")[0] for mode in modes}
call("select_timelines",save_ids=[])
assert call("get_app_state")["selected_save_ids"] == []
path, source = save()
(root/"reopen-before.json").write_bytes(source)
assert call("project_action",action="open",path=str(path))["loaded"]
ready(path)
assert path.read_bytes() == source
for mode in modes:
    assert render(front,mode,"saved-reopened")[0] == before[mode], mode
path2, source2 = save()
(root/"reopen-after.json").write_bytes(source2)
reopen_delta = document_difference(json.loads(source),json.loads(source2))
print("PLANAR_MIRROR_REOPEN_DOCUMENT",json.dumps({"exact":not reopen_delta,"delta":reopen_delta[:32]},sort_keys=True),flush=True)
assert path2 == path and not reopen_delta,"ordinary mirror save/reopen changed project document"
path3, source3 = save()
assert path3 == path and source3 == source2
assert seed.read_bytes() == seed_bytes
(root/"report.json").write_text(json.dumps(results,indent=2),encoding="utf-8")
call("delete_timeline", save_id=second)
deleted = {mode:render(front,mode,"deleted")[0] for mode in modes}
assert all(deleted[mode] != before[mode] for mode in modes)
call("history_action",action="undo")
assert all(render(front,mode,"delete-undo")[0] == before[mode] for mode in modes)
call("history_action",action="redo")
assert all(render(front,mode,"delete-redo")[0] == deleted[mode] for mode in modes)
call("history_action",action="undo")
assert all(render(front,mode,"delete-restored")[0] == before[mode] for mode in modes)
_, restored_source = save()
(root/"delete-before.json").write_bytes(source2)
(root/"delete-after.json").write_bytes(restored_source)
restored_json_exact = json.loads(restored_source) == json.loads(source2)
def indexed_document(doc):
    rows = doc["timelines"]
    indexed = {}
    siblings = {}
    for row in rows:
        sid = row["id"]
        index = row["parent_tree_index"]
        parent_id = row["parent"]
        assert isinstance(sid,str) and sid and sid not in indexed
        assert type(index) is int and index >= 0
        assert isinstance(parent_id,str) and parent_id
        assert index not in siblings.setdefault(parent_id,set())
        siblings[parent_id].add(index)
        indexed[sid] = row
    assert all(parent_id == "root" or parent_id in indexed for parent_id in siblings)
    assert all(indices == set(range(len(indices))) for indices in siblings.values())
    out = dict(doc)
    out["timelines"] = indexed
    project_doc = dict(doc["project"])
    work_camera = project_doc.pop("work_camera")
    out["project"] = project_doc
    return out, work_camera


def camera_eye(camera):
    x,z,y = camera["focus"]
    azimuth = math.radians(camera["angle_xy"])
    elevation = math.radians(camera["angle_z"])
    distance = camera["zoom"]
    return (x + distance*math.cos(azimuth)*math.cos(elevation),
            y - distance*math.sin(azimuth)*math.cos(elevation),
            z + distance*math.sin(elevation))


def camera_rounding_bound(camera):
    quantum = 0.5e-5
    angle = math.radians(quantum)
    return math.sqrt(3)*(2*quantum + 2*(abs(camera["zoom"])+quantum)*angle)


def focus_for(sid):
    x,y,z = call("get_timeline",save_id=sid)["world_pos"]
    return [x,z,y]


before_doc = json.loads(source2)
restored_doc = json.loads(restored_source)
before_indexed, before_work = indexed_document(before_doc)
restored_indexed, restored_work = indexed_document(restored_doc)
scene_delta = document_difference(before_indexed,restored_indexed)
restored_scene_exact = not scene_delta
work_keys = {"focus","angle_xy","angle_z","angle_look_xy","angle_look_z","roll","zoom"}
expected_before_focus = focus_for(blue)
expected_after_focus = focus_for(second)
eye_error = math.dist(camera_eye(before_work),camera_eye(restored_work))
eye_bound = camera_rounding_bound(before_work)+camera_rounding_bound(restored_work)
work_camera_expected = (set(before_work)==set(restored_work)==work_keys
    and before_work["focus"] == expected_before_focus
    and restored_work["focus"] == expected_after_focus
    and not document_difference(
        {key:before_work[key] for key in ("angle_look_xy","angle_look_z","roll")},
        {key:restored_work[key] for key in ("angle_look_xy","angle_look_z","roll")})
    and eye_error <= eye_bound)
_, restored_second = save()
restored_canonical_exact = restored_second == restored_source
(root/"delete-second.json").write_bytes(restored_second)
print("PLANAR_MIRROR_DELETE_DOCUMENT",json.dumps({"raw_exact":restored_json_exact,
     "scene_exact":restored_scene_exact,"scene_delta":scene_delta[:32],
     "work_camera_expected":work_camera_expected,"eye_error":eye_error,"eye_bound":eye_bound,
     "before_focus":before_work["focus"],"expected_before_focus":expected_before_focus,
     "after_focus":restored_work["focus"],"expected_after_focus":expected_after_focus,
     "canonical_second":restored_canonical_exact},sort_keys=True),flush=True)
assert restored_scene_exact and work_camera_expected and restored_canonical_exact, "mirror deletion undo changed scene or native work camera"
print("native mirror capture deletion, undo and redo recreated exact scenes",flush=True)

call("set_timeline_values",save_id=panel,frame=0,values={"VISIBLE":False})
own_hidden = {mode:render(front,mode,"own-hidden")[0] for mode in modes}
call("set_planar_mirror",save_id=panel,enabled=False)
assert all(render(front,mode,"own-hidden-disabled")[0] == own_hidden[mode] for mode in modes)
call("set_planar_mirror",save_id=panel,enabled=True)
call("set_timeline_values",save_id=panel,frame=0,values={"VISIBLE":True})
assert all(render(front,mode,"own-visible")[0] == before[mode] for mode in modes)

call("set_renderer_visibility",renderer="standard",targets=[{"save_id":panel,"visible":False}])
mode_hidden = render(front,"standard","mode-hidden")[0]
assert render(front,"realistic","mode-other-visible")[0] == before["realistic"]
call("set_planar_mirror",save_id=panel,enabled=False)
assert render(front,"standard","mode-hidden-disabled")[0] == mode_hidden
call("set_planar_mirror",save_id=panel,enabled=True)
call("set_renderer_visibility",renderer="standard",targets=[{"save_id":panel,"visible":True}])
assert render(front,"standard","mode-restored")[0] == before["standard"]

parent = obj("controller","visibility parent")
position = call("get_timeline",save_id=panel)["world_pos"]
call("set_timeline_parent",save_id=panel,parent_save_id=parent,space="local")
assert call("get_timeline",save_id=panel)["world_pos"] == position
assert all(render(front,mode,"parent-visible")[0] == before[mode] for mode in modes)
call("set_timeline_values",save_id=parent,frame=0,values={"VISIBLE":False})
parent_hidden = {mode:render(front,mode,"parent-hidden")[0] for mode in modes}
call("history_action",action="undo")
assert all(render(front,mode,"parent-visible-undo")[0] == before[mode] for mode in modes)
call("history_action",action="redo")
assert all(render(front,mode,"parent-hidden-redo")[0] == parent_hidden[mode] for mode in modes)
call("set_planar_mirror",save_id=panel,enabled=False)
assert all(render(front,mode,"parent-hidden-disabled")[0] == parent_hidden[mode] for mode in modes)
call("set_planar_mirror",save_id=panel,enabled=True)
call("set_timeline_values",save_id=parent,frame=0,values={"VISIBLE":True})
assert all(render(front,mode,"parent-visible-restored")[0] == before[mode] for mode in modes)
print("native mirror own, inherited and renderer visibility exact",flush=True)

call("set_timeline_values",save_id=parent,frame=0,values={"SCA_X":1.6,"SCA_Y":0.8})
call("set_timeline_values",save_id=panel,frame=0,values={"ROT_Z":160})
call("set_planar_mirror",save_id=panel,enabled=False)
call("set_planar_mirror",save_id=second,enabled=False)
for mode in modes:
    off = render(front,mode,"scaled-parent-off")
    rgb(panel,"#f03010")
    tinted = render(front,mode,"scaled-parent-visible")
    rgb(panel,"#b0b0b0")
    assert render(front,mode,"scaled-parent-off-restored")[0] == off[0]
    area = interior(mask(off[1],tinted[1]))
    swap(True)
    direct_swap = render(front,mode,"scaled-parent-off-swap")
    swap(False)
    unaffected = {i for i in area if pixel_delta(off[1],direct_swap[1],i) <= 2}
    assert len(unaffected) >= 100,(mode,len(unaffected))
    mirror(panel,True)
    reflected = render(front,mode,"scaled-parent-reflection")
    swap(True)
    reflected_swap = render(front,mode,"scaled-parent-reflection-swap")
    swap(False)
    switched = sum(
        (reflected[1][3*i] > reflected[1][3*i+2]+12 and
         reflected_swap[1][3*i+2] > reflected_swap[1][3*i]+12) or
        (reflected[1][3*i+2] > reflected[1][3*i]+12 and
         reflected_swap[1][3*i] > reflected_swap[1][3*i+2]+12)
        for i in unaffected)
    print("PLANAR_MIRROR_PARENT",mode,len(unaffected),switched,flush=True)
    assert switched >= 5,(mode,switched)
    mirror(panel,False)
print("native planar reflection retained RGB under nonuniform parent and local rotation",flush=True)
print("native mirror visible surfaces, off controls and saved project reopen verified",flush=True)
for row in results:
    assert row["zero_exact"] and row["global_off_exact"] and row["disabled_exact"], row
    assert row["front_independent"] == row["oblique_independent"] == 0, row
    assert row["front_black"] >= 100 and row["oblique_black"] >= 100, ("planar mirror never affected its visible surface",row)
    assert row["reflected_color_changed"] >= 10 and row["reflected_color_switched"] >= 5, ("planar capture omitted independently reflected red or blue",row)
assert restored_scene_exact and work_camera_expected and restored_canonical_exact,"mirror deletion undo changed scene or native work camera"
print("native planar mirrors projected independent RGB reflections in both views and renderers",flush=True)
