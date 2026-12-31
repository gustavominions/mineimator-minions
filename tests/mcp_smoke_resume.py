import argparse
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib
import hashlib


parser = argparse.ArgumentParser(description="native PNG sequence regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--trace", required=True, type=Path)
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

def steps(job):
    rows = []
    for line in opts.trace.read_text(errors="replace").splitlines():
        if not line.startswith("SMOKE_RESUME_STEP "):
            continue
        fields = dict(field.split("=") for field in line.split()[1:])
        if int(fields.pop("job")) == job:
            rows.append({key:float(value) if key=="before_max" else int(value) for key,value in fields.items()})
    return rows


def resets(job):
    rows=[]
    for line in opts.trace.read_text(errors="replace").splitlines():
        if not line.startswith("SMOKE_RESUME_RESET "):
            continue
        fields=dict(field.split("=") for field in line.split()[1:])
        if int(fields.pop("job"))==job:
            rows.append({key:float(value) if key=="after_max" else int(value) for key,value in fields.items()})
    return rows


def diff_pixels(a,b):
    rgba_a,rgba_b = png_rgba(a),png_rgba(b)
    assert len(rgba_a) == len(rgba_b) == 192*128*4
    return sum(rgba_a[i:i+4] != rgba_b[i:i+4] for i in range(0,len(rgba_a),4))


with tempfile.TemporaryDirectory(prefix="minions-smoke-resume-") as tmp:
    root = Path(tmp)
    call("project_action",action="new",name="smoke-seed",folder=str(root/"project"))
    camera = call("create_object",type="camera",name="smoke camera")["save_id"]
    cube = call("create_object",type="cube",name="smoke volume",
                values={"SCA_X":3,"SCA_Y":3,"SCA_Z":3,"POS_Z":24,"ALPHA":0.35,"RGB_MUL":"#FFFFFF"})["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-150,60],target=[0,0,24])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    call("set_playback",marker=7,tempo=30,playing=False)
    seed_path = Path(call("project_action",action="save")["path"])
    seed_bytes = seed_path.read_bytes()
    document = json.loads(seed_bytes)
    row = next(t for t in document["timelines"] if t["id"]==cube)
    row.update(smoke_sim_enabled=True,smoke_sim_emit=True,smoke_sim_live_preview=True,
               smoke_sim_density=3.75,smoke_sim_buoyancy=0.75,smoke_sim_dissipation=0.9,
               smoke_sim_emission_strength=1.5,smoke_sim_resolution=32,
               smoke_sim_baked=False,smoke_sim_affect_simulations=True)
    project = seed_path.with_name("smoke-live.miproject")
    source = json.dumps(document,ensure_ascii=True,separators=(",",":")).encode()
    project.write_bytes(source)
    base = dict(camera_save_id=camera,width=192,height=128,fps=30,start_frame=0,end_frame=8,
                renderer="standard",remove_background=True)
    names = [f"frame_{i}.png" for i in range(1,9)]

    def ready_project():
        assert call("project_action",action="open",path=str(project))["loaded"]
        def ready():
            app=call("get_app_state")
            return app if app["assets_ready"] and not app["window_state"] and Path(app["project_file"]).resolve()==project.resolve() else None
        app=wait(ready)
        wait(lambda:call("render_queue_status")["editor_idle"])
        assert not app["project_changed"] and app["project_tempo"]==30
        return app

    def run(label,skip=None):
        before=ready_project()
        target=root/label
        occupied={}
        if skip is not None:
            target.mkdir()
            for name,data in zip(names[:4],skip[:4]):
                path=target/name
                path.write_bytes(data)
                stat=path.stat()
                occupied[name]=(data,stat.st_mtime_ns,stat.st_ino,stat.st_size)
        args=dict(base,output_directory=str(target))
        if skip is not None:
            args["resume_existing"]=True
        started=call("export_image_sequence",**args)
        assert started["started"] and started["total_frames"]==8,started
        done=terminal(started["job_id"])
        trace=steps(int(started["job_id"]))
        reset=resets(int(started["job_id"]))
        print("native smoke resume status "+json.dumps({"label":label,"status":done,"reset":reset,"steps":trace},sort_keys=True),flush=True)
        assert len(reset)==1 and reset[0]["result"]==1 and reset[0]["after_active"]==0 and reset[0]["after_max"]==0,(label,reset)
        assert done["state"]=="succeeded" and done["frames_done"]==done["total_frames"]==8,done
        if skip is None:
            assert "skipped_frames" not in done or done["skipped_frames"]==0,done
        else:
            assert done["skipped_frames"]==4,done
        assert done["camera_save_id"]==camera
        assert sorted(p.name for p in target.iterdir())==names
        for name,previous in occupied.items():
            path=target/name
            stat=path.stat()
            assert (path.read_bytes(),stat.st_mtime_ns,stat.st_ino,stat.st_size)==previous,name
        frames=[png(target/name) for name in names]
        wait(lambda:call("render_queue_status")["editor_idle"])
        after=call("get_app_state")
        for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height",
                    "timeline_marker","project_tempo"):
            assert after[key]==before[key],(label,key,before[key],after[key])
        assert project.read_bytes()==source and seed_path.read_bytes()==seed_bytes
        print("native smoke resume trace "+json.dumps({"label":label,"steps":trace,
              "png":[hashlib.sha256(data).hexdigest() for data in frames]},sort_keys=True),flush=True)
        assert trace and trace[0]["before_active"]==0 and trace[0]["before_max"]==0, (label,trace)
        return frames,trace

    first,trace_a=run("full-a")
    second,trace_b=run("full-b")
    assert first==second and trace_a==trace_b, "uninterrupted native smoke references are not deterministic"
    assert {row["output"] for row in trace_a}==set(range(8)),trace_a
    assert all(any(row["before_active"]>0 for row in trace_a if row["output"]==i) for i in range(1,8)),trace_a
    print("native smoke uninterrupted references exact and initial domains empty",flush=True)
    resumed,trace_resume=run("resumed",first)
    assert resumed[:4]==first[:4]
    assert {row["output"] for row in trace_resume}==set(range(4,8)),trace_resume
    differences=[diff_pixels(a,b) for a,b in zip(first[4:],resumed[4:])]
    assert any(differences), ("native resumed live-smoke missing frames were pixel-exact",differences)
    print("native smoke resumed missing-frame pixel differences "+json.dumps(differences),flush=True)
    print("native smoke resume baseline changes missing rendered pixels after skipped frames",flush=True)
