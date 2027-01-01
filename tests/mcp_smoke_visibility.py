import argparse
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib
import hashlib
import copy


parser = argparse.ArgumentParser(description="native smoke render regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--output-directory", required=True, type=Path)
parser.add_argument("--renderer", choices=("standard","realistic"), default="standard")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if error or raw:
        return result
    return json.loads(result["content"][0]["text"])


def wait(predicate, timeout=180):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        state = predicate()
        if state:
            return state
        time.sleep(0.05)
    raise AssertionError("PNG sequence did not reach expected state")


def export_status(job_id):
    return call("get_export_status", job_id=job_id)


def terminal(job_id):
    return wait(lambda: (state if (state := export_status(job_id))["state"] not in ("starting", "running") else None))


def png(path):
    data = path.read_bytes()
    assert data.startswith(b"\x89PNG\r\n\x1a\n") and data.endswith(bytes.fromhex("0000000049454e44ae426082"))
    assert struct.unpack(">II", data[16:24]) == (192, 128), path
    return data



def png_rgba(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    header = None
    compressed = bytearray()
    palette = b""
    transparency = b""
    while pos < len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        assert len(body) == length and zlib.crc32(kind + body) & 0xffffffff == struct.unpack_from(">I", data, pos + 8 + length)[0]
        pos += length + 12
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            compressed.extend(body)
        elif kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            transparency = body
        elif kind == b"IEND":
            break
    assert header is not None and pos == len(data)
    width, height, depth, color, compression, filtering, interlace = header
    assert (width, height) == (192, 128) and depth == 8 and (compression, filtering, interlace) == (0, 0, 0), header
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color]
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    previous = bytearray(stride)
    rgba = bytearray()
    for y in range(height):
        start = y * (stride + 1)
        mode = raw[start]
        assert 0 <= mode <= 4, mode
        row = bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if mode == 1:
                row[x] = (row[x] + a) & 255
            elif mode == 2:
                row[x] = (row[x] + b) & 255
            elif mode == 3:
                row[x] = (row[x] + ((a + b) // 2)) & 255
            elif mode == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[x] = (row[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        for x in range(0, stride, channels):
            value = row[x:x + channels]
            if color == 6:
                rgba.extend(value)
            elif color == 2:
                alpha = 0 if transparency and tuple(value) == struct.unpack(">HHH", transparency) else 255
                rgba.extend(value + bytes((alpha,)))
            elif color == 3:
                index = value[0]
                assert index * 3 + 3 <= len(palette)
                rgba.extend(palette[index * 3:index * 3 + 3])
                rgba.append(transparency[index] if index < len(transparency) else 255)
            elif color == 4:
                gray, alpha = value
                rgba.extend((gray, gray, gray, alpha))
            else:
                gray = value[0]
                alpha = 0 if transparency and gray == struct.unpack(">H", transparency)[0] else 255
                rgba.extend((gray, gray, gray, alpha))
        previous = row
    return bytes(rgba)


def diff_pixels(a,b):
    rgba_a,rgba_b=png_rgba(a),png_rgba(b)
    assert len(rgba_a)==len(rgba_b)==192*128*4
    return sum(rgba_a[i:i+4]!=rgba_b[i:i+4] for i in range(0,len(rgba_a),4))


opts.output_directory.mkdir(parents=True,exist_ok=False)
with tempfile.TemporaryDirectory(prefix="minions-smoke-binding-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="smoke-visibility-seed",folder=str(root/"project"))
    camera=call("create_object",type="camera",name="smoke camera")["save_id"]
    cube=call("create_object",type="cube",name="smoke volume",
              values={"SCA_X":3,"SCA_Y":3,"SCA_Z":3,"POS_Z":24,"ALPHA":1,"RGB_MUL":"#FF8030"})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-150,60],target=[0,0,24])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    call("set_playback",marker=7,tempo=30,playing=False)
    seed_path=Path(call("project_action",action="save")["path"])
    seed_bytes=seed_path.read_bytes()
    enabled_doc=json.loads(seed_bytes)
    row=next(t for t in enabled_doc["timelines"] if t["id"]==cube)
    row.update(smoke_sim_enabled=True,smoke_sim_emit=True,smoke_sim_live_preview=True,
               smoke_sim_density=3.75,smoke_sim_buoyancy=0.75,smoke_sim_dissipation=0.9,
               smoke_sim_emission_strength=1.5,smoke_sim_resolution=32,
               smoke_sim_baked=False,smoke_sim_affect_simulations=True)
    disabled_doc=copy.deepcopy(enabled_doc)
    next(t for t in disabled_doc["timelines"] if t["id"]==cube)["smoke_sim_enabled"]=False
    empty_doc=copy.deepcopy(disabled_doc)
    empty_doc["timelines"]=[t for t in empty_doc["timelines"] if t["id"]!=cube]
    mask_enabled_doc=copy.deepcopy(enabled_doc)
    mask_disabled_doc=copy.deepcopy(disabled_doc)
    mask=[1,1,1]
    mask[{"standard":1,"realistic":2}[opts.renderer]]=0
    for doc in (mask_enabled_doc,mask_disabled_doc):
        next(t for t in doc["timelines"] if t["id"]==cube)["mode_visible"]=mask

    cube_before=call("get_timeline",save_id=cube)
    parent=call("create_object",type="folder",name="smoke visibility parent")["save_id"]
    call("set_timeline_parent",save_id=cube,parent_save_id=parent,space="world")
    call("set_timeline_values",save_id=parent,frame=0,values={"VISIBLE":False})
    call("set_playback",marker=7,tempo=30,playing=False)
    parent_live=call("get_timeline",save_id=parent)
    cube_live=call("get_timeline",save_id=cube)
    assert not parent_live["values"].get("VISIBLE",True) and not parent_live["hide"]
    assert cube_live["parent_save_id"]==parent and not cube_live["hide"]
    assert cube_live["world_pos"]==cube_before["world_pos"] and all(cube_live["renderer_visibility"].values())
    clone=call("project_action",action="save_as",name="smoke-hidden-parent-seed",folder=str(root/"parent-project"))
    assert clone["saved"] and seed_path.read_bytes()==seed_bytes
    parent_seed_path=Path(clone["path"])
    parent_seed_bytes=parent_seed_path.read_bytes()
    parent_enabled_doc=json.loads(parent_seed_bytes)
    parent_smoke=next(t for t in parent_enabled_doc["timelines"] if t["id"]==cube)
    parent_smoke.update({k:v for k,v in row.items() if k.startswith("smoke_sim_")})
    parent_disabled_doc=copy.deepcopy(parent_enabled_doc)
    next(t for t in parent_disabled_doc["timelines"] if t["id"]==cube)["smoke_sim_enabled"]=False
    parent_empty_doc=copy.deepcopy(parent_disabled_doc)
    parent_empty_doc["timelines"]=[t for t in parent_empty_doc["timelines"] if t["id"]!=cube]

    sources={}
    for label,doc in (("enabled",enabled_doc),("disabled",disabled_doc),("empty",empty_doc),
                      ("mask-enabled",mask_enabled_doc),("mask-disabled",mask_disabled_doc),
                      ("parent-enabled",parent_enabled_doc),("parent-disabled",parent_disabled_doc),
                      ("parent-empty",parent_empty_doc)):
        home=parent_seed_path if label.startswith("parent-") else seed_path
        path=home.with_name(label+".miproject")
        source=json.dumps(doc,ensure_ascii=True,separators=(",",":")).encode()
        path.write_bytes(source)
        sources[label]=(path,source)
    base=dict(camera_save_id=camera,width=192,height=128,fps=30,start_frame=0,end_frame=8,
              renderer=opts.renderer,remove_background=False)
    if opts.renderer=="realistic":
        base["samples"]=2
    names=[f"frame_{i}.png" for i in range(1,9)]

    def run(label,source_label):
        project,source=sources[source_label]
        assert call("project_action",action="open",path=str(project))["loaded"]
        def ready():
            app=call("get_app_state")
            return app if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve()==project.resolve() else None
        before=wait(ready)
        wait(lambda:call("render_queue_status")["editor_idle"])
        assert not before["project_changed"] and before["project_tempo"]==30
        if source_label.startswith("mask-"):
            live=call("get_timeline",save_id=cube)
            assert not live["hide"] and live["renderer_visibility"]==dict(zip(
                ("quick","standard","realistic"),map(bool,mask))),live
        if source_label.startswith("parent-"):
            inherited=call("get_timeline",save_id=parent)
            assert not inherited["values"].get("VISIBLE",True) and not inherited["hide"],inherited
            if source_label!="parent-empty":
                live=call("get_timeline",save_id=cube)
                assert live["parent_save_id"]==parent and not live["hide"],live
                assert live["world_pos"]==cube_before["world_pos"] and all(live["renderer_visibility"].values()),live
        target=root/label
        started=call("export_image_sequence",output_directory=str(target),**base)
        assert started["started"] and started["total_frames"]==8,started
        done=terminal(started["job_id"])
        print("native smoke visibility status "+json.dumps({"label":label,"status":done},sort_keys=True),flush=True)
        assert done["state"]=="succeeded" and done["frames_done"]==done["total_frames"]==8 and done["camera_save_id"]==camera,done
        assert sorted(p.name for p in target.iterdir())==names
        frames=[png(target/name) for name in names]
        for i in (0,7):
            (opts.output_directory/f"{label}-{i+1}.png").write_bytes(frames[i])
        print("native smoke visibility PNG "+json.dumps({"label":label,"sha256":[hashlib.sha256(data).hexdigest() for data in frames]},sort_keys=True),flush=True)
        wait(lambda:call("render_queue_status")["editor_idle"])
        after=call("get_app_state")
        for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height",
                    "timeline_marker","project_tempo"):
            assert before[key]==after[key],(label,key,before[key],after[key])
        assert seed_path.read_bytes()==seed_bytes and parent_seed_path.read_bytes()==parent_seed_bytes
        assert all(path.read_bytes()==data for path,data in sources.values())
        return frames

    empty=run("empty","empty")
    empty_b=run("empty-b","empty")
    disabled=run("disabled-a","disabled")
    disabled_b=run("disabled-b","disabled")
    enabled=run("enabled","enabled")
    assert empty==empty_b and disabled==disabled_b, "ordinary scene controls not deterministic"
    assert all(all(alpha==255 for alpha in png_rgba(frame)[3::4]) for frame in empty+disabled), "opaque ordinary controls required"
    positive=[diff_pixels(a,b) for a,b in zip(empty,disabled)]
    smoke_diff=[diff_pixels(a,b) for a,b in zip(disabled,enabled)]
    evolution=[diff_pixels(enabled[0],frame) for frame in enabled]
    assert all(p>0 for p in positive), ("ordinary cube not visible",positive)
    rgba=[png_rgba(frame) for frame in enabled]
    opacity=[sum(alpha==255 for alpha in pixels[3::4]) for pixels in rgba]
    nonblack=[sum(any(pixels[i:i+3]) for i in range(0,len(pixels),4)) for pixels in rgba]
    outside_counts=[]
    footprints=[]
    for empty_frame,disabled_frame,enabled_pixels in zip(empty,disabled,rgba):
        empty_pixels=png_rgba(empty_frame)
        disabled_pixels=png_rgba(disabled_frame)
        visible=[(i%192,i//192) for i in range(192*128)
                 if empty_pixels[i*4:i*4+4]!=disabled_pixels[i*4:i*4+4]]
        assert visible, "ordinary volume geometry missing"
        # The renderer's largest volume gather radius is six half-resolution texels;
        # allow another two for interpolation and pixel centers, plus two pixels slack.
        left=max(0,min(x for x,y in visible)-18)
        right=min(191,max(x for x,y in visible)+18)
        top=max(0,min(y for x,y in visible)-18)
        bottom=min(127,max(y for x,y in visible)+18)
        outside=[i for i in range(192*128) if not(left<=i%192<=right and top<=i//192<=bottom)]
        assert len(outside)>192*128//4,("insufficient outside control",left,right,top,bottom)
        footprints.append([left,right,top,bottom])
        outside_counts.append(sum(enabled_pixels[i*4:i*4+4]!=disabled_pixels[i*4:i*4+4] for i in outside))
        for corner in (0,191,127*192,192*128-1):
            assert enabled_pixels[4*corner:4*corner+4]==disabled_pixels[4*corner:4*corner+4], "sky corner changed"
    print("native smoke product footprint comparisons "+json.dumps({"bounds":footprints,"outside_changed":outside_counts,"inside_changed":smoke_diff,"evolution":evolution}),flush=True)
    assert all(count==192*128 for count in opacity) and all(count>0 for count in nonblack),(opacity,nonblack)
    assert not any(outside_counts) and all(count>0 for count in smoke_diff) and any(evolution),(outside_counts,smoke_diff,evolution)
    print(f"native {opts.renderer} smoke renders locally evolving density with exact outside scene",flush=True)
    mask_off=run("mask-disabled","mask-disabled")
    mask_on_a=run("mask-enabled-a","mask-enabled")
    mask_on_b=run("mask-enabled-b","mask-enabled")
    parent_empty=run("parent-empty","parent-empty")
    parent_off=run("parent-disabled","parent-disabled")
    parent_on_a=run("parent-enabled-a","parent-enabled")
    parent_on_b=run("parent-enabled-b","parent-enabled")
    controls={"mask":[diff_pixels(a,b) for a,b in zip(empty,mask_off)],
              "parent":[diff_pixels(a,b) for a,b in zip(parent_empty,parent_off)]}
    leakage={"mask_a":[diff_pixels(a,b) for a,b in zip(mask_off,mask_on_a)],
             "mask_b":[diff_pixels(a,b) for a,b in zip(mask_off,mask_on_b)],
             "parent_a":[diff_pixels(a,b) for a,b in zip(parent_off,parent_on_a)],
             "parent_b":[diff_pixels(a,b) for a,b in zip(parent_off,parent_on_b)]}
    print("native smoke visibility mask and inheritance "+json.dumps({"renderer":opts.renderer,
          "mask":mask,"controls":controls,"leakage":leakage,"visible":smoke_diff}),flush=True)
    assert not any(controls["mask"]) and not any(controls["parent"]),controls
    assert not any(count for counts in leakage.values() for count in counts),leakage
    print(f"native {opts.renderer} smoke respects renderer visibility and inherited visibility",flush=True)
