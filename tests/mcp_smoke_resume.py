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


parser = argparse.ArgumentParser(description="native live smoke resume regression for a disposable editor")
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
with tempfile.TemporaryDirectory(prefix="minions-smoke-resume-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="smoke-resume-seed",folder=str(root/"project"))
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
    sources={}
    for label,doc in (("enabled",enabled_doc),("disabled",disabled_doc),("empty",empty_doc)):
        path=seed_path.with_name(label+".miproject")
        source=json.dumps(doc,ensure_ascii=True,separators=(",",":")).encode()
        path.write_bytes(source)
        sources[label]=(path,source)
    base=dict(camera_save_id=camera,width=192,height=128,fps=30,renderer=opts.renderer,remove_background=False)
    if opts.renderer=="realistic":
        base["samples"]=2
    statuses={}

    def run(label,source_label,prefix=(),start=0,end=8):
        project,source=sources[source_label]
        assert call("project_action",action="open",path=str(project))["loaded"]
        def ready():
            app=call("get_app_state")
            return app if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve()==project.resolve() else None
        before=wait(ready)
        wait(lambda:call("render_queue_status")["editor_idle"])
        assert not before["project_changed"] and before["project_tempo"]==30
        scene=call("list_timelines")
        camera_data=call("get_timeline",save_id=camera)
        target=root/label
        count=end-start
        names=[f"frame_{i}.png" for i in range(1,count+1)]
        if prefix:
            target.mkdir()
            for name,frame in zip(names,prefix):
                (target/name).write_bytes(frame)
        started=call("export_image_sequence",output_directory=str(target),start_frame=start,end_frame=end,
                     resume_existing=bool(prefix),**base)
        assert started["started"] and started["total_frames"]==count,started
        done=terminal(started["job_id"])
        statuses[label]=done
        print("native smoke resume status "+json.dumps({"label":label,"status":done},sort_keys=True),flush=True)
        assert done["state"]=="succeeded" and done["frames_done"]==done["total_frames"]==count and done["camera_save_id"]==camera,done
        if prefix:
            assert done["resume_existing"] is True and done["skipped_frames"] == len(prefix),done
        else:
            assert done.get("skipped_frames",0)==0 and not done.get("resume_existing",False),done
        assert sorted(p.name for p in target.iterdir())==names
        frames=[png(target/name) for name in names]
        assert frames[:len(prefix)]==list(prefix),("resume prefix changed",label)
        for i,frame in enumerate(frames):
            (opts.output_directory/f"{label}-{i+1}.png").write_bytes(frame)
        print("native smoke resume PNG "+json.dumps({"label":label,"sha256":[hashlib.sha256(data).hexdigest() for data in frames]},sort_keys=True),flush=True)
        wait(lambda:call("render_queue_status")["editor_idle"])
        after=call("get_app_state")
        for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height",
                    "timeline_marker","project_tempo","selected_save_ids"):
            assert before[key]==after[key],(label,key,before[key],after[key])
        assert call("list_timelines")==scene and call("get_timeline",save_id=camera)==camera_data
        assert seed_path.read_bytes()==seed_bytes and all(path.read_bytes()==data for path,data in sources.values())
        return frames

    empty=run("empty","empty")
    disabled=run("disabled","disabled")
    disabled_b=run("disabled-repeat","disabled")
    enabled=run("enabled","enabled")
    enabled_b=run("enabled-repeat","enabled")
    assert disabled==disabled_b and enabled==enabled_b,"fresh project repeat differs before attempting resume"
    assert all(all(alpha==255 for alpha in png_rgba(frame)[3::4]) for frame in empty+disabled+enabled)
    disabled_resume=run("disabled-resume","disabled",disabled[:2])
    assert disabled_resume==disabled
    resumed=run("enabled-resume","enabled",enabled[:2])
    assert resumed[:2]==enabled[:2]

    footprints=[]
    differences=[]
    outside_changes=[]
    for i,(clear,off,full,resume) in enumerate(zip(empty,disabled,enabled,resumed)):
        a,b,c,d=map(png_rgba,(clear,off,full,resume))
        visible=[(j%192,j//192) for j in range(192*128) if a[j*4:j*4+4]!=b[j*4:j*4+4]]
        assert visible
        left=max(0,min(x for x,y in visible)-18)
        right=min(191,max(x for x,y in visible)+18)
        top=max(0,min(y for x,y in visible)-18)
        bottom=min(127,max(y for x,y in visible)+18)
        outside=[j for j in range(192*128) if not(left<=j%192<=right and top<=j//192<=bottom)]
        assert len(outside)>192*128//4
        footprints.append([left,right,top,bottom])
        assert sum(c[j*4:j*4+4]!=b[j*4:j*4+4] for j in range(192*128))>0
        assert not any(c[j*4:j*4+4]!=b[j*4:j*4+4] for j in outside)
        differences.append(sum(c[j*4:j*4+4]!=d[j*4:j*4+4] for j in range(192*128)))
        outside_changes.append(sum(c[j*4:j*4+4]!=d[j*4:j*4+4] for j in outside))
    print("native smoke resume footprint "+json.dumps({"bounds":footprints,"full_resume_changed":differences,
          "outside_changed":outside_changes},sort_keys=True),flush=True)
    assert resumed==enabled and not any(differences) and not any(outside_changes),(differences,outside_changes)
    def work(label):
        return int(statuses[label]["progress"]["render_iterations_done"])
    assert work("enabled-resume")==work("enabled")
    assert work("disabled-resume")*8==work("disabled")*6
    if opts.renderer=="realistic":
        assert statuses["enabled-resume"]["completed_samples"]==statuses["enabled"]["completed_samples"]
        assert statuses["disabled-resume"]["completed_samples"]*8==statuses["disabled"]["completed_samples"]*6

    nonzero=run("enabled-nonzero","enabled",start=2,end=8)
    nonzero_b=run("enabled-nonzero-repeat","enabled",start=2,end=8)
    assert nonzero==nonzero_b,"fresh nonzero-start live export differs across identical runs"
    suffix_delta=[diff_pixels(a,b) for a,b in zip(enabled[2:],nonzero)]
    prefix_delta=[diff_pixels(a,b) for a,b in zip(enabled,nonzero)]
    print("native live smoke nonzero range "+json.dumps({"start_frame":2,"suffix_changed":suffix_delta,
          "prefix_changed":prefix_delta},sort_keys=True),flush=True)
    if opts.renderer=="standard":
        assert nonzero==enabled[:6] and prefix_delta==[0]*6

    assert call("project_action",action="open",path=str(sources["enabled"][0]))["loaded"]
    call("add_keyframe",save_id=cube,frame=8,values={"POS_Z":24})
    baked_state=call("configure_smoke_simulation",save_id=cube,bake=True,live_preview=False)
    assert baked_state["smoke_simulation_settings"]["baked"] and not baked_state["smoke_simulation_settings"]["live_preview"]
    baked_path=seed_path.with_name("baked.miproject")
    saved=call("project_action",action="save",path=str(baked_path))
    assert saved["saved"] and Path(saved["path"]).resolve()==baked_path.resolve()
    sources["baked"]=(baked_path,baked_path.read_bytes())
    cache=baked_path.parent/".mine-imator-volume-cache"/cube
    cache_frames=[cache/f"frame_{i}.vxsmoke" for i in range(8)]
    assert all(path.is_file() and path.stat().st_size>20 for path in cache_frames)
    cache_bytes={path:path.read_bytes() for path in cache_frames}
    baked=run("baked","baked")
    baked_resume=run("baked-resume","baked",baked[:2])
    assert baked_resume==baked and work("baked-resume")==work("baked")
    assert all(path.read_bytes()==data for path,data in cache_bytes.items())

    missing=cache_frames[2]
    missing.unlink()
    partial=run("baked-missing","baked")
    partial_repeat=run("baked-missing-repeat","baked")
    partial_resume=run("baked-missing-resume","baked",partial[:2])
    assert partial==partial_repeat==partial_resume and work("baked-missing-resume")==work("baked-missing")
    assert not missing.exists() and all(path.read_bytes()==data for path,data in cache_bytes.items() if path!=missing)
    print(f"native {opts.renderer} smoke resume preserves all frame bytes and actual replay work",flush=True)
