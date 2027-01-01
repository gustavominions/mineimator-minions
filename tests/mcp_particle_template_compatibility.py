import argparse
import base64
import json
import math
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor",required=True,type=int)
parser.add_argument("--output-directory",required=True,type=Path)
parser.add_argument("--case", choices=("splash","generic","unknown"), required=True)
parser.add_argument("--preset", required=True, type=Path)
opts=parser.parse_args()
opts.output_directory.mkdir(parents=True,exist_ok=True)
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid=0

def call(name, /, *, image=False, **args):
    global rid
    rid+=1
    request=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
        "params":{"name":name,"arguments":args}}).encode(),headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(request,timeout=120) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    if image:
        data=base64.b64decode(result["content"][1]["data"],validate=True)
        return data
    return json.loads(result["content"][0]["text"])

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


def release(base):
    active=call("get_app_state")
    assert active["project_folder"] and Path(active["project_folder"]).resolve().is_relative_to(base),active
    folder=Path(tempfile.mkdtemp(prefix=".particle-template-release-",dir=opts.output_directory.resolve())).resolve()
    assert not folder.is_relative_to(base)
    call("project_action",action="new",name="particle-template-release",folder=str(folder))
    deadline=time.monotonic()+30
    idle=0
    while time.monotonic()<deadline:
        state=call("get_app_state")
        diagnostics=call("get_asset_diagnostics")
        if (state["assets_ready"] and not state["window_state"] and not state["placing"] and
            not state["timeline_playing"] and not state["project_changed"] and state["timeline_count"]==0 and
            not state["selected_save_ids"] and Path(state["project_folder"]).resolve()==folder and
            Path(state["project_file"]).resolve()==folder/"particle-template-release.miproject" and not diagnostics["project_loading"]):
            idle+=1
            if idle==2:
                return
        else:
            idle=0
        time.sleep(.25)
    raise AssertionError(("native particle-template fixture project not released",state,diagnostics))


def changed_pixels(a,b):
    return sum(a[i:i+4]!=b[i:i+4] for i in range(0,len(a),4))

source=opts.preset.read_bytes()
doc=json.loads(source)
types=doc["particles"]["types"]
assert len(types)==1 and types[0]["temp_type"]=="template" and types[0]["sprite_template"]=="splash"
assert types[0]["sprite_template_still_frame"] and types[0]["sprite_template_random_frame"]
replacement={"splash":"splash","generic":"generic","unknown":"fixture_missing_particle_template"}[opts.case]
needle=b'"sprite_template": "splash"'
assert source.count(needle)==1
variant=source.replace(needle, ('"sprite_template": "'+replacement+'"').encode(),1)
expected=json.loads(source)
expected["particles"]["types"][0]["sprite_template"]=replacement
assert json.loads(variant)==expected
assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-particle-template-") as tmp:
    root=Path(tmp).resolve()
    preset=root/"rain.miparticles"
    preset.write_bytes(variant)
    folder=root/"project"
    call("project_action",action="new",name="particle-template",folder=str(folder))
    print("native particle template import begin",opts.case,flush=True)
    result=call("import_asset_to_scene",path=str(preset))
    print("native particle template import complete",opts.case,json.dumps(result,sort_keys=True),flush=True)
    assert result["ok"] and result["created_count"]==1,result
    sid=result["created_timelines"][0]["save_id"]
    playback=call("set_playback",marker=0,tempo=30,playing=False)
    assert playback["project_tempo"]==30,playback
    settings=call("configure_particles",save_id=sid)
    assert settings["spawn_constant"] and settings["spawn_amount"]==15000
    settings=call("configure_particles",save_id=sid,spawn_constant=False,spawn_amount=40,
        spawn_region_use=True,spawn_region_type="box",spawn_region_box_size=[40,40,0],
        destroy_at_amount=True,destroy_at_amount_val=100)
    assert not settings["spawn_constant"] and settings["spawn_amount"]==40
    keys=call("set_keyframes",save_id=sid,keyframes=[
        {"frame":0,"values":{"POS_Z":24,"SPAWN":0,"CUSTOM_SEED":1,"SEED":1729}},
        {"frame":10,"values":{"POS_Z":24,"SPAWN":1,"CUSTOM_SEED":1,"SEED":1729}}])
    assert keys["completed"]==2,keys
    camera=call("create_object",type="camera",name="particle camera",
        values={"POS_X":0,"POS_Y":-100,"POS_Z":24,"ROT_X":0,"ROT_Y":0,"ROT_Z":0,"CAM_FOV":45})["save_id"]
    call("set_environment",ground_show=False,sky_clouds_show=False)
    call("select_timelines",save_ids=[camera])
    call("set_playback",marker=0,playing=False)
    saved=call("project_action",action="save")
    assert saved["saved"],saved
    scene=Path(saved["path"])
    authored=json.loads(scene.read_bytes())
    timeline=next(x for x in authored["timelines"] if x["id"]==sid)
    template=next(x for x in authored["templates"] if x["id"]==timeline["temp"])
    ptype=template["particles"]["types"][0]
    print("native particle template authored",opts.case,json.dumps(ptype,sort_keys=True),flush=True)
    assert ptype["temp_type"]=="template"
    expected_template="generic" if opts.case=="unknown" else opts.case
    assert ptype["sprite_template"]==expected_template,ptype
    assert timeline["keyframes"]["10"]["SEED"]==1729,timeline
    saved_bytes=scene.read_bytes()
    modes=("standard","realistic")

    def render(name,frame):
        state=call("set_playback",marker=frame,playing=False)
        assert state["timeline_marker"]==frame and not state["timeline_playing"] and state["project_tempo"]==30,state
        row=call("get_timeline",save_id=sid)
        values=row["values"]
        assert row["world_pos"]==[0,0,24] and values["CUSTOM_SEED"] and values["SEED"]==1729,row
        assert values.get("SPAWN",True)==(frame==10),row
        print("native particle seeded scrub",opts.case,name,json.dumps({"frame":frame,
            "tempo":state["project_tempo"],"world_pos":row["world_pos"],"values":values},sort_keys=True),flush=True)
        time.sleep(.25)
        images={}
        for mode in modes:
            image=call("render_camera_frame",image=True,camera_save_id=camera,renderer=mode,
                frame=frame,width=192,height=128,samples=2)
            images[mode]=png_rgba(image)
            (opts.output_directory/(name+"-"+mode+".png")).write_bytes(image)
        assert scene.read_bytes()==saved_bytes and preset.read_bytes()==variant and opts.preset.read_bytes()==source
        return images

    blank=render("blank",0)
    preburst=render("preburst",9)
    assert preburst==blank
    live=render("live",10)
    counts={mode:changed_pixels(preburst[mode],live[mode]) for mode in modes}
    print("native particle seeded emission pixels",opts.case,counts,flush=True)
    assert all(count>0 for count in counts.values()),counts
    rewind=render("rewind",0)
    assert rewind==blank and render("replay-preburst",9)==blank
    replay=render("replay",10)
    assert replay==live
    assert call("project_action",action="open",path=str(scene))["loaded"]
    call("select_timelines",save_ids=[camera])
    reopened_blank=render("reopened-blank",0)
    assert reopened_blank==blank and render("reopened-preburst",9)==blank
    reopened_live=render("reopened-live",10)
    assert reopened_live==live
    (opts.output_directory/"result.json").write_text(json.dumps({"case":opts.case,"sprite":ptype["sprite_template"],
        "seed":1729,"pixels":counts},sort_keys=True))
    for mode in modes:
        (opts.output_directory/(mode+".rgba")).write_bytes(live[mode])
    release(root)
    assert opts.preset.read_bytes()==source
print("native particle template import seeded emission, rewind and reopen exact",opts.case,flush=True)
