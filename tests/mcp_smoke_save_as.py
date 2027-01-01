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


parser = argparse.ArgumentParser(description="native baked smoke Save As regression for a disposable editor")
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
with tempfile.TemporaryDirectory(prefix="minions-smoke-save-as-") as tmp:
    root=Path(tmp).resolve()
    call("project_action",action="new",name="smoke-save-as-seed",folder=str(root/"seed"))
    camera=call("create_object",type="camera",name="camera")["save_id"]
    cube=call("create_object",type="cube",name="volume",
              values={"SCA_X":3,"SCA_Y":3,"SCA_Z":3,"POS_Z":24,"ALPHA":1,"RGB_MUL":"#FF8030"})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-150,60],target=[0,0,24])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    call("set_playback",marker=7,tempo=30,playing=False)
    seed_path=Path(call("project_action",action="save")["path"]).resolve()
    assert seed_path.is_relative_to(root)
    seed_bytes=seed_path.read_bytes()
    enabled=json.loads(seed_bytes)
    row=next(t for t in enabled["timelines"] if t["id"]==cube)
    row.update(smoke_sim_enabled=True,smoke_sim_emit=True,smoke_sim_live_preview=True,
               smoke_sim_density=3.75,smoke_sim_buoyancy=0.75,smoke_sim_dissipation=0.9,
               smoke_sim_emission_strength=1.5,smoke_sim_resolution=32,
               smoke_sim_baked=False,smoke_sim_affect_simulations=True)
    disabled=copy.deepcopy(enabled)
    next(t for t in disabled["timelines"] if t["id"]==cube)["smoke_sim_enabled"]=False
    sources={}
    for label,doc in (("disabled",disabled),("live",enabled),("baked",enabled)):
        folder=root/("source-"+label)
        folder.mkdir()
        path=folder/(label+".miproject")
        path.write_bytes(json.dumps(doc,ensure_ascii=True,separators=(",",":")).encode())
        sources[label]=path

    def open_project(path):
        assert path.resolve().is_relative_to(root)
        assert call("project_action",action="open",path=str(path))["loaded"]
        def ready():
            app=call("get_app_state")
            return app if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve()==path.resolve() else None
        before=wait(ready)
        wait(lambda:call("render_queue_status")["editor_idle"])
        assert not before["project_changed"],before
        return before

    def cache_snapshot(path):
        base=path.parent/".mine-imator-volume-cache"
        owned=base/cube
        assert base.resolve().is_relative_to(root) and owned.resolve().is_relative_to(root)
        assert not base.is_symlink() and not owned.is_symlink()
        if not owned.exists():
            return {}
        assert owned.is_dir()
        out={}
        for frame in owned.iterdir():
            assert frame.is_file() and not frame.is_symlink() and frame.resolve().is_relative_to(root)
            assert frame.name.startswith("frame_") and frame.name.endswith(".vxsmoke")
            index=int(frame.stem.removeprefix("frame_"))
            data=frame.read_bytes()
            assert data[:4]==b"VXSM" and len(data)==20+32**3 and struct.unpack_from("<I",data,16)[0]==index
            out[frame.name]=data
        return out

    baked=sources["baked"]
    open_project(baked)
    call("add_keyframe",save_id=cube,frame=8,values={"POS_Z":24})
    baked_state=call("configure_smoke_simulation",save_id=cube,bake=True,live_preview=False)
    assert baked_state["smoke_simulation_settings"]["baked"] and not baked_state["smoke_simulation_settings"]["live_preview"]
    saved=call("project_action",action="save",path=str(baked))
    assert saved["saved"] and Path(saved["path"]).resolve()==baked.resolve()
    source_cache=cache_snapshot(baked)
    assert all(f"frame_{i}.vxsmoke" in source_cache for i in range(8))
    assert source_cache and not cache_snapshot(sources["disabled"]) and not cache_snapshot(sources["live"])
    source_bytes={label:path.read_bytes() for label,path in sources.items()}
    baked_row=next(t for t in json.loads(source_bytes["baked"])["timelines"] if t["id"]==cube)
    assert baked_row["smoke_sim_baked"] and baked_row["smoke_sim_enabled"] and not baked_row["smoke_sim_live_preview"]

    base=dict(camera_save_id=camera,width=192,height=128,fps=30,start_frame=0,end_frame=8,
              renderer=opts.renderer,remove_background=False)
    if opts.renderer=="realistic":
        base["samples"]=2
    names=[f"frame_{i}.png" for i in range(1,9)]

    def render(path,label):
        before=open_project(path)
        project_bytes=path.read_bytes()
        cache_before=cache_snapshot(path)
        state=call("list_timelines")
        camera_data=call("get_timeline",save_id=camera)
        target=root/("frames-"+label)
        started=call("export_image_sequence",output_directory=str(target),**base)
        assert started["started"] and started["total_frames"]==8,started
        done=terminal(started["job_id"])
        assert done["state"]=="succeeded" and done["frames_done"]==done["total_frames"]==8 and done["camera_save_id"]==camera,done
        assert sorted(p.name for p in target.iterdir())==names
        frames=[png(target/name) for name in names]
        for i in (0,7):
            (opts.output_directory/f"{label}-{i+1}.png").write_bytes(frames[i])
        print("native smoke Save As PNG "+json.dumps({"label":label,"sha256":[hashlib.sha256(data).hexdigest() for data in frames]},sort_keys=True),flush=True)
        wait(lambda:call("render_queue_status")["editor_idle"])
        after=call("get_app_state")
        for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height",
                    "timeline_marker","project_tempo","selected_save_ids"):
            assert before[key]==after[key],(label,key,before[key],after[key])
        assert call("list_timelines")==state and call("get_timeline",save_id=camera)==camera_data
        assert path.read_bytes()==project_bytes and cache_snapshot(path)==cache_before
        return frames

    controls={}
    clones={}
    copies={}
    clone_docs={}
    clone_caches={}
    for label,path in sources.items():
        reference=render(path,label+"-source")
        repeat=render(path,label+"-source-repeat")
        assert repeat==reference,(label,"same-folder save/reopen reference differs")
        controls[label]=reference
        assert path.read_bytes()==source_bytes[label]
        destination=root/(label+"-copy")
        assert not destination.exists() and not destination.is_symlink()
        saved=call("project_action",action="save_as",name=label+"-copy",folder=str(destination))
        assert saved["saved"],saved
        clone=Path(saved["path"]).resolve()
        assert clone.is_file() and clone.parent==destination and clone.is_relative_to(root)
        assert path.read_bytes()==source_bytes[label]
        clones[label]=clone
        clone_docs[label]=clone.read_bytes()
        clone_caches[label]=cache_snapshot(clone)
        copies[label]=render(clone,label+"-copy")
        assert clone.read_bytes()==clone_docs[label] and cache_snapshot(clone)==clone_caches[label]
        assert path.read_bytes()==source_bytes[label] and cache_snapshot(baked)==source_cache
    assert controls["disabled"]==copies["disabled"] and controls["live"]==copies["live"]
    assert not clone_caches["disabled"] and not clone_caches["live"]
    assert all(all(alpha==255 for alpha in png_rgba(frame)[3::4]) for frames in controls.values() for frame in frames)
    positive={label:[diff_pixels(a,b) for a,b in zip(controls["disabled"],controls[label])]
              for label in ("live","baked")}
    assert all(count>0 for counts in positive.values() for count in counts),positive
    assert render(baked,"baked-source-after-copy")==controls["baked"]
    assert all(path.read_bytes()==source_bytes[label] for label,path in sources.items())
    assert seed_path.read_bytes()==seed_bytes and cache_snapshot(baked)==source_cache
    row=next(t for t in json.loads(clone_docs["baked"])["timelines"] if t["id"]==cube)
    assert row["smoke_sim_baked"] and row["smoke_sim_enabled"] and not row["smoke_sim_live_preview"]
    differences=[diff_pixels(a,b) for a,b in zip(controls["baked"],copies["baked"])]
    print("native smoke Save As oracle "+json.dumps({"renderer":opts.renderer,"source_cache_frames":len(source_cache),
          "copy_cache_frames":len(clone_caches["baked"]),"cache_exact":clone_caches["baked"]==source_cache,
          "copy_changed_pixels":differences,"positive_controls":positive,
          "copy_matches_disabled":copies["baked"]==controls["disabled"]},sort_keys=True),flush=True)
    assert clone_caches["baked"]==source_cache and copies["baked"]==controls["baked"],differences
    print(f"native {opts.renderer} baked smoke Save As preserves cache bytes and actual frames",flush=True)
