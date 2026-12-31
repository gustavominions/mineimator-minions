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


parser = argparse.ArgumentParser(description="native PNG sequence regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
parser.add_argument("--trace", required=True, type=Path)
parser.add_argument("--evidence", required=True, type=Path)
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


def bindings(job):
    rows=[]
    pending=None
    for line in opts.trace.read_text(errors="replace").splitlines():
        if line.startswith("SMOKE_BIND_PROBE "):
            fields={key:int(value) for key,value in (item.split("=") for item in line.split()[1:])}
            if fields.pop("job")==job:
                assert pending is None,("missing actual shader stage submission",pending)
                pending=fields
        elif line.startswith("SMOKE_BIND_STAGE ") and pending is not None:
            pending.update({key:int(value) for key,value in (item.split("=") for item in line.split()[1:])})
            rows.append(pending)
            pending=None
    assert pending is None,("missing actual shader stage submission",pending)
    return rows


def composite(job,prefix="SMOKE_COMP_"):
    rows=[]
    for line in opts.trace.read_text(errors="replace").splitlines():
        if not line.startswith(prefix):
            continue
        kind,*fields=line.split()
        row=dict(field.split("=") for field in fields)
        if int(row.pop("job"))!=job:
            continue
        parsed={"kind":kind}
        for key,value in row.items():
            parsed[key]=value if key=="phase" else (float(value) if key=="alpha" and kind=="SMOKE_COMP_STATE" else int(value))
        rows.append(parsed)
    return rows


def diff_pixels(a,b):
    rgba_a,rgba_b=png_rgba(a),png_rgba(b)
    assert len(rgba_a)==len(rgba_b)==192*128*4
    return sum(rgba_a[i:i+4]!=rgba_b[i:i+4] for i in range(0,len(rgba_a),4))


opts.evidence.mkdir(parents=True,exist_ok=False)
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
    sources={}
    for label,doc in (("enabled",enabled_doc),("disabled",disabled_doc),("empty",empty_doc)):
        path=seed_path.with_name(label+".miproject")
        source=json.dumps(doc,ensure_ascii=True,separators=(",",":")).encode()
        path.write_bytes(source)
        sources[label]=(path,source)
    base=dict(camera_save_id=camera,width=192,height=128,fps=30,start_frame=0,end_frame=8,
              renderer="standard",remove_background=False)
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
        target=root/label
        started=call("export_image_sequence",output_directory=str(target),**base)
        assert started["started"] and started["total_frames"]==8,started
        done=terminal(started["job_id"])
        trace=bindings(int(started["job_id"]))
        comp=composite(int(started["job_id"]))
        tone=composite(int(started["job_id"]),"SMOKE_TONE_")
        print("native smoke binding status "+json.dumps({"label":label,"status":done,"bindings":trace,"composite":comp,"tonemap":tone},sort_keys=True),flush=True)
        assert done["state"]=="succeeded" and done["frames_done"]==done["total_frames"]==8 and done["camera_save_id"]==camera,done
        assert sorted(p.name for p in target.iterdir())==names
        frames=[png(target/name) for name in names]
        for i in (0,7):
            (opts.evidence/f"{label}-{i+1}.png").write_bytes(frames[i])
        print("native smoke binding PNG "+json.dumps({"label":label,"sha256":[hashlib.sha256(data).hexdigest() for data in frames]},sort_keys=True),flush=True)
        wait(lambda:call("render_queue_status")["editor_idle"])
        after=call("get_app_state")
        for key in ("active_camera_save_id","project_changed","project_video_width","project_video_height",
                    "timeline_marker","project_tempo"):
            assert before[key]==after[key],(label,key,before[key],after[key])
        assert seed_path.read_bytes()==seed_bytes and all(path.read_bytes()==data for path,data in sources.values())
        return frames,trace,comp,tone

    empty,empty_trace,empty_comp,empty_tone=run("empty","empty")
    disabled,disabled_trace,disabled_comp,disabled_tone=run("disabled-a","disabled")
    disabled_b,disabled_b_trace,disabled_b_comp,disabled_b_tone=run("disabled-b","disabled")
    enabled,enabled_trace,enabled_comp,enabled_tone=run("enabled","enabled")
    positive=[diff_pixels(a,b) for a,b in zip(empty,disabled)]
    smoke_diff=[diff_pixels(a,b) for a,b in zip(disabled,enabled)]
    evolution=[diff_pixels(enabled[0],frame) for frame in enabled]
    print("native smoke binding decoded comparisons "+json.dumps({"cube_vs_empty":positive,
          "enabled_vs_disabled":smoke_diff,"enabled_evolution":evolution},sort_keys=True),flush=True)
    assert disabled==disabled_b and not empty_trace and not disabled_trace and not disabled_b_trace, "ordinary visible controls not deterministic"
    assert all(p>0 for p in positive), ("ordinary cube not visible",positive)
    assert {row["output"] for row in enabled_trace}==set(range(8)),enabled_trace
    empty_ref="eac1261f5ae2ba8fd1fed69d5ff1a3b532b40127f8b04e3bb65a8b7c61180da2"
    disabled_ref="f07e31913d8d5c5460d26e4a51790735f96c0f546d38ea6cb218f08bf21b1eab"
    assert all(hashlib.sha256(frame).hexdigest()==empty_ref for frame in empty), "native empty control changed from baseline"
    assert all(hashlib.sha256(frame).hexdigest()==disabled_ref for frame in disabled), "native disabled cube changed from baseline"
    assert all(row["sprite_valid"]==1 and row["texture_is_sprite"]==0 and row["texture"]>0 and row["sprite"]!=row["texture"] and
               row["active"]>0 and row["atlas_width"]==192 and row["atlas_height"]==192 and row["alpha_nonzero"]>0 and
               row["loaded"]==1 and row["surface_mode"]==0 and row["requested"]==row["texture"]==row["resolved"]
               for row in enabled_trace),enabled_trace
    print("native smoke binding exact ordinary controls and actual resolved density texture verified",flush=True)
    rgba=[png_rgba(frame) for frame in enabled]
    opacity=[sum(alpha==255 for alpha in pixels[3::4]) for pixels in rgba]
    nonblack=[sum(any(pixels[i:i+3]) for i in range(0,len(pixels),4)) for pixels in rgba]
    print("native smoke binding opaque and nonblack pixels "+json.dumps({"opaque":opacity,"nonblack":nonblack}),flush=True)
    assert not empty_comp and not disabled_comp and not disabled_b_comp
    phases={"input","volume","input_after_volume","destination_before","input_after_clear","destination_after","source_after"}
    for frame in (0,7):
        snapshots=[r for r in enabled_comp if r["output"]==frame and r["kind"]=="SMOKE_COMP_READ"]
        assert len(snapshots)==len(phases) and {r["phase"] for r in snapshots}==phases,snapshots
        assert all(r["safe"]==1 and r["state_equal"]==1 for r in snapshots),snapshots
        phase={r["phase"]:r for r in snapshots}
        for kind in ("SMOKE_COMP_IDENT","SMOKE_COMP_STATE","SMOKE_COMP_SAMPLER","SMOKE_COMP_FOOTPRINT"):
            assert len([r for r in enabled_comp if r["output"]==frame and r["kind"]==kind])==1,enabled_comp
        ident=next(r for r in enabled_comp if r["output"]==frame and r["kind"]=="SMOKE_COMP_IDENT")
        sampler=next(r for r in enabled_comp if r["output"]==frame and r["kind"]=="SMOKE_COMP_SAMPLER")
        footprint=next(r for r in enabled_comp if r["output"]==frame and r["kind"]=="SMOKE_COMP_FOOTPRINT")
        volume=phase["volume"]
        assert volume["format"]==4 and volume["width"]==96 and volume["height"]==64
        assert 0<volume["alpha"]<96*64 and 0<volume["rgb"]<96*64,(volume,footprint)
        assert 0<footprint["left"]<=footprint["right"]<95 and 0<footprint["top"]<=footprint["bottom"]<63,footprint
        assert ident["alias"]==0 and ident["source"]!=ident["dest"]
        assert phase["input"]["id"]==ident["source"] and phase["destination_after"]["id"]==ident["dest"]
        assert phase["input"]["format"]==phase["destination_after"]["format"]==4
        for name in ("input_after_volume","input_after_clear","source_after"):
            assert phase[name]==dict(phase["input"],phase=name),(name,phase)
        assert phase["destination_after"]["opaque"]==phase["destination_after"]["rgb"]==192*128
        assert sampler["source_texture"]==sampler["resolved"]>0,sampler
    print("native smoke volume preserves transparent outside and composites to distinct HDR surface",flush=True)
    for label,rows in (("empty",empty_tone),("disabled-a",disabled_tone),("disabled-b",disabled_b_tone),("enabled",enabled_tone)):
        assert len(rows)==8, (label,rows)
        for frame in (0,7):
            keys=[r for r in rows if r["output"]==frame and r["kind"]=="SMOKE_TONE_IDENT"]
            snapshots=[r for r in rows if r["output"]==frame and r["kind"]=="SMOKE_TONE_READ"]
            assert len(keys)==1 and len(snapshots)==3,(label,keys,snapshots)
            ident=keys[0]
            phase={r["phase"]:r for r in snapshots}
            assert set(phase)=={"input_before_clear","input_after_clear","destination_after"}, phase
            assert all(r["safe"]==1 and r["state_equal"]==1 and r["width"]==192 and r["height"]==128 for r in snapshots),snapshots
            before=phase["input_before_clear"]
            cleared=phase["input_after_clear"]
            dest=phase["destination_after"]
            assert before["id"]==cleared["id"]==ident["source"] and dest["id"]==ident["dest"]
            assert before["opaque"]==before["rgb"]==192*128,(label,before)
            if label=="enabled":
                comp_dest=[r for r in enabled_comp if r["kind"]=="SMOKE_COMP_READ" and r["phase"]=="destination_after" and r["output"]==frame]
                assert len(comp_dest)==1 and comp_dest[0]["id"]==before["id"] and comp_dest[0]["opaque"]==before["opaque"]
                assert before["id"] in (ident["hdr0"],ident["hdr1"]),ident
            assert ident["alias"]==0 and ident["source"]!=ident["dest"]
            assert before["format"]==4 and dest["format"]==0
            assert before["opaque"]==cleared["opaque"]==dest["opaque"]==192*128
            assert before==dict(cleared,phase="input_before_clear"),(label,before,cleared)
            assert dest["rgb"]==192*128,(label,dest)
    print("native smoke tonemap preserves distinct HDR source and opaque output",flush=True)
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
    print("native smoke product footprint comparisons "+json.dumps({"bounds":footprints,"outside_changed":outside_counts,"inside_changed":smoke_diff,"evolution":evolution}),flush=True)
    assert all(count==192*128 for count in opacity) and all(count>0 for count in nonblack),(opacity,nonblack)
    assert not any(outside_counts) and all(count>0 for count in smoke_diff) and any(evolution),(outside_counts,smoke_diff,evolution)
    print("native smoke product renders locally evolving density with exact outside scene",flush=True)
