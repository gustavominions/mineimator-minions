import argparse
import base64
import hashlib
import os
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native RGB channel material graph regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0
legacy_manifest=[]
legacy_recording=True


def call(name, /, *, error=False, raw=False, **args):
    global rid
    rid += 1
    data = json.dumps({"jsonrpc": "2.0", "id": rid, "method": "tools/call",
                       "params": {"name": name, "arguments": args}}).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    assert "error" not in reply, reply
    result = reply["result"]
    assert bool(result.get("isError", False)) == error, (name, args, result)
    return result if raw or error else json.loads(result["content"][0]["text"])



STEPS = 8
LOW = (230, 20, 35)
HIGH = (12, 201, 255)


def ramp(bin):
    den = STEPS - 1
    return tuple((a * (den - bin) + b * bin + den // 2) // den for a, b in zip(LOW, HIGH))


def png(path, axis, cutout):
    n = 128

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)

    rows = []
    for y in range(n):
        row = bytearray([0])
        for x in range(n):
            rgb = ramp((x if axis == "u" else y) * STEPS // n) if axis else (255, 255, 255)
            alpha = 0 if cutout and 12 <= x % 32 < 20 and 12 <= y % 32 < 20 else 255
            row.extend((*rgb, alpha))
        rows.append(row)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def decode_png(image):
    assert image.startswith(b"\x89PNG\r\n\x1a\n")
    offset = 8
    compressed = bytearray()
    while offset < len(image):
        length, tag = struct.unpack(">I4s", image[offset:offset + 8])
        data = image[offset + 8:offset + 8 + length]
        if tag == b"IHDR":
            width, height, depth, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", data)
        elif tag == b"IDAT":
            compressed.extend(data)
        offset += length + 12
    assert (width, height, depth, compression, filtering, interlace) == (192, 192, 8, 0, 0, 0)
    assert color in (2, 6), color
    channels = 4 if color == 6 else 3
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    result = []
    prev = bytearray(stride)
    for y in range(height):
        method = raw[y * (stride + 1)]
        assert method <= 4
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = row[x - channels] if x >= channels else 0
            b = prev[x]
            c = prev[x - channels] if x >= channels else 0
            if method == 0:
                add = 0
            elif method == 1:
                add = a
            elif method == 2:
                add = b
            elif method == 3:
                add = (a + b) // 2
            else:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                add = a if pa <= pb and pa <= pc else b if pb <= pc else c
            row[x] = (row[x] + add) & 255
        result.extend(tuple(row[x:x + channels]) + (() if channels == 4 else (255,)) for x in range(0, stride, channels))
        prev = row
    return result


def render(camera, mode):
    kwargs = dict(camera_save_id=camera, renderer=mode, frame=0, width=192, height=192)
    if mode == "realistic":
        kwargs["samples"] = 2
    result = call("render_camera_frame", raw=True, **kwargs)
    pixels=decode_png(base64.b64decode(result["content"][1]["data"], validate=True))
    if legacy_recording:
        legacy_manifest.append([mode,hashlib.sha256(bytes(x for pixel in pixels for x in pixel)).hexdigest()])
    return pixels



def node(n,op,inputs):
    return {"id":n,"op":op,"inputs":inputs}


def color(n,rgb):
    return {"id":n,"op":"color","value":rgb}


def scalar(n,value):
    return {"id":n,"op":"scalar","value":value}


def graph(version,nodes,outputs):
    return {"version":version,"nodes":nodes,"outputs":outputs}


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-rgb-nodes-") as tmp:
    folder=Path(tmp)
    call("project_action",action="new",name="rgb-nodes",folder=tmp)
    camera=call("create_object",type="camera",name="camera")["save_id"]
    shape=call("create_object",type="cube",name="target",values={"POS_Z":8})["save_id"]
    other=call("create_object",type="cube",name="bystander",values={"POS_Y":22,"POS_Z":8,"RGB_MUL":"#00FF00"})["save_id"]
    call("camera_look_at",save_id=camera,pos=[-65,0,8],target=[0,0,8])
    call("set_environment",ground_show=False,sky_clouds_show=False)
    path=folder/"white.png"
    png(path,None,False)
    resource=call("import_asset",type="texture",path=str(path))
    assert resource["ready"]
    call("bind_resource",save_id=shape,slot="texture",resource_save_id=resource["save_id"])
    call("set_playback",marker=0,playing=False)
    call("select_timelines",save_ids=[other])
    modes=("standard","realistic")

    uniform=graph(5,[color(1,[.25,.5,.75]),node(2,"red",[1]),node(3,"green",[1]),
        node(4,"blue",[1]),node(5,"combine_rgb",[4,2,3]),node(6,"rgb_luma",[1])],
        {"tint":5,"roughness":3,"metallic":2,"emissive":6})
    active=call("set_shader_graph",save_id=shape,graph=uniform)
    assert active["graph"]==uniform
    outputs=active["outputs"]
    assert outputs["tint"]==[.75,.25,.5] and outputs["roughness"]==.5 and outputs["metallic"]==.25
    assert abs(outputs["emissive"]-.4649)<1e-12
    equal=graph(1,[color(1,outputs["tint"]),scalar(2,outputs["roughness"]),scalar(3,outputs["metallic"]),
                   scalar(4,outputs["emissive"])],{"tint":1,"roughness":2,"metallic":3,"emissive":4})
    images={mode:render(camera,mode) for mode in modes}
    call("set_shader_graph",save_id=shape,graph=equal)
    assert {mode:render(camera,mode) for mode in modes}==images

    checker5=graph(5,[{"id":1,"op":"uv_checker","cells":3},node(2,"one_minus",[1]),
        node(3,"combine_rgb",[1,2,1])],{"tint":3})
    checker2=graph(2,[{"id":1,"op":"uv_checker","cells":3},color(2,[0,1,0]),color(3,[1,0,1]),
        node(4,"mix",[2,3,1])],{"tint":4})
    c2=call("set_shader_graph",save_id=shape,graph=checker2)
    checker_images={mode:render(camera,mode) for mode in modes}
    c5=call("set_shader_graph",save_id=shape,graph=checker5)
    assert c5["graph"]==checker5 and c5["outputs"]==c2["outputs"]
    assert {mode:render(camera,mode) for mode in modes}==checker_images
    assert all(checker_images[mode]!=images[mode] for mode in modes)

    gradient5=graph(5,[color(1,[1,0,0]),node(2,"red",[1]),node(3,"green",[1]),
        node(4,"combine_rgb",[3,3,2]),{"id":5,"op":"uv_gradient","axis":"v","steps":8,"inputs":[1,4]}],
        {"tint":5,"metallic":3})
    gradient4=graph(4,[color(1,[1,0,0]),color(2,[0,0,1]),scalar(3,0),
        {"id":4,"op":"uv_gradient","axis":"v","steps":8,"inputs":[1,2]}],{"tint":4,"metallic":3})
    g4=call("set_shader_graph",save_id=shape,graph=gradient4)
    gradient_images={mode:render(camera,mode) for mode in modes}
    g5=call("set_shader_graph",save_id=shape,graph=gradient5)
    assert g5["graph"]==gradient5 and g5["outputs"]==g4["outputs"]
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    assert all(gradient_images[mode]!=checker_images[mode] for mode in modes)
    assert call("get_app_state")["selected_save_ids"]==[other]
    call("history_action",action="undo")
    assert call("get_shader_graph",save_id=shape)==g4
    call("history_action",action="redo")
    assert call("get_shader_graph",save_id=shape)==g5

    saved=call("project_action",action="save")
    records={row["id"]:row for row in json.loads(Path(saved["path"]).read_text(encoding="utf-8"))["timelines"]}
    assert json.loads(records[shape]["material_graph"])==gradient5 and "material_graph" not in records[other]
    for invalid in (
        dict(uniform,version=1),dict(uniform,version=2),dict(uniform,version=3),dict(uniform,version=4),
        dict(equal,version=5),graph(5,[scalar(1,.5),node(2,"red",[1])],{"roughness":2}),
        graph(5,[color(1,[1,0,0]),node(2,"combine_rgb",[1,1,1])],{"tint":2}),
        graph(5,[{"id":1,"op":"uv_checker","cells":3},node(2,"combine_rgb",[1,1,1]),
                 node(3,"blue",[2])],{"roughness":3}),
        dict(gradient5,nodes=gradient5["nodes"]+[node(6,"red",[5])],outputs={"tint":5,"metallic":6}),
        dict(gradient5,nodes=gradient5["nodes"]+[{"id":6,"op":"uv_checker","cells":3}]),
    ):
        call("set_shader_graph",save_id=shape,graph=invalid,error=True)
        assert call("get_shader_graph",save_id=shape)==g5 and not call("get_app_state")["project_changed"]
    assert call("set_shader_graph",save_id=shape,graph=gradient5)==g5
    assert not call("get_app_state")["project_changed"]
    call("project_action",action="open",path=saved["path"])
    assert call("get_shader_graph",save_id=shape)==g5
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    duplicate=call("duplicate_timeline",save_id=shape)["save_id"]
    assert duplicate!=shape
    expected_duplicate=dict(g5,save_id=duplicate)
    observed_duplicate=call("get_shader_graph",save_id=duplicate)
    assert observed_duplicate==expected_duplicate, {
        key: {"expected":expected_duplicate.get(key),"observed":observed_duplicate.get(key)}
        for key in expected_duplicate.keys() | observed_duplicate.keys()
        if expected_duplicate.get(key)!=observed_duplicate.get(key)
    }
    cleared=call("set_shader_graph",save_id=duplicate,graph=None)
    assert cleared["save_id"]==duplicate and cleared["graph"] is None and cleared["status"]=="empty"
    assert call("get_shader_graph",save_id=shape)==g5
    call("history_action",action="undo")
    assert call("get_shader_graph",save_id=duplicate)==expected_duplicate
    assert call("get_shader_graph",save_id=shape)==g5
    call("history_action",action="redo")
    assert call("get_shader_graph",save_id=duplicate)==cleared
    assert call("get_shader_graph",save_id=shape)==g5
    duplicate_gradient={mode:render(camera,mode) for mode in modes}
    print("V6 baseline duplicate scene changed pixels", {
        mode:sum(a!=b for a,b in zip(duplicate_gradient[mode],gradient_images[mode])) for mode in modes},flush=True)
    assert call("delete_timeline",save_id=duplicate)["deleted_save_id"]==duplicate
    call("get_shader_graph",save_id=duplicate,error=True)
    call("select_timelines",save_ids=[other])
    assert call("get_shader_graph",save_id=shape)==g5
    restored_gradient={mode:render(camera,mode) for mode in modes}
    assert restored_gradient==gradient_images, {
        mode:sum(a!=b for a,b in zip(restored_gradient[mode],gradient_images[mode])) for mode in modes}
    print("V6 original camera baseline restored: exact pixels after duplicate removal",flush=True)
    uniform6=graph(6,[scalar(1,.25),scalar(2,0),scalar(3,1),node(4,"remap01",[1,2,3]),
        node(5,"smoothstep",[1,2,3]),node(6,"step",[1,1]),node(7,"remap01",[1,3,2]),
        node(8,"combine_rgb",[4,5,7])],{"tint":8,"roughness":4,"metallic":5,"emissive":6})
    u6=call("set_shader_graph",save_id=shape,graph=uniform6)
    assert u6["graph"]==uniform6 and u6["outputs"]=={
        "tint":[.25,.15625,.75],"roughness":.25,"metallic":.15625,"emissive":1}
    uniform1=graph(1,[color(1,[.25,.15625,.75]),scalar(2,.25),scalar(3,.15625),scalar(4,1)],
        {"tint":1,"roughness":2,"metallic":3,"emissive":4})
    u6_images={mode:render(camera,mode) for mode in modes}
    call("set_shader_graph",save_id=shape,graph=uniform1)
    assert {mode:render(camera,mode) for mode in modes}==u6_images

    checker6=graph(6,[{"id":1,"op":"uv_checker","cells":3},scalar(2,.5),node(3,"step",[1,2]),
        node(4,"one_minus",[3]),node(5,"combine_rgb",[3,4,3])],{"tint":5})
    call("set_shader_graph",save_id=shape,graph=gradient4)
    current_gradient_images={mode:render(camera,mode) for mode in modes}
    assert current_gradient_images==gradient_images
    call("set_shader_graph",save_id=shape,graph=checker2)
    current_checker_images={mode:render(camera,mode) for mode in modes}
    assert current_checker_images==checker_images
    c6=call("set_shader_graph",save_id=shape,graph=checker6)
    assert c6["graph"]==checker6 and c6["outputs"]==c2["outputs"]
    current_checker6_images={mode:render(camera,mode) for mode in modes}
    assert current_checker6_images==current_checker_images, {
        mode:sum(a!=b for a,b in zip(current_checker6_images[mode],current_checker_images[mode])) for mode in modes}
    assert all(u6_images[mode]!=current_checker6_images[mode] for mode in modes)

    gradient6=graph(6,[color(1,[1,0,0]),scalar(2,.25),scalar(3,1),scalar(4,0),
        node(5,"step",[2,3]),node(6,"smoothstep",[3,4,3]),node(7,"combine_rgb",[5,5,6]),
        {"id":8,"op":"uv_gradient","axis":"v","steps":8,"inputs":[1,7]}],{"tint":8,"metallic":5})
    g6=call("set_shader_graph",save_id=shape,graph=gradient6)
    assert g6["graph"]==gradient6 and g6["outputs"]==g4["outputs"]
    current_gradient6_images={mode:render(camera,mode) for mode in modes}
    assert current_gradient6_images==current_gradient_images, {
        mode:sum(a!=b for a,b in zip(current_gradient6_images[mode],current_gradient_images[mode])) for mode in modes}
    assert all(current_gradient6_images[mode]!=current_checker6_images[mode] for mode in modes)
    call("history_action",action="undo")
    assert call("get_shader_graph",save_id=shape)==c6
    call("history_action",action="redo")
    assert call("get_shader_graph",save_id=shape)==g6
    saved=call("project_action",action="save")
    for invalid in (dict(uniform6,version=5),dict(uniform1,version=6),
        graph(6,[scalar(1,.5),node(2,"smoothstep",[1,1,1])],{"roughness":2}),
        graph(6,[color(1,[1,0,0]),node(2,"step",[1,1])],{"metallic":2}),
        dict(checker6,outputs={"tint":5,"roughness":3})):
        call("set_shader_graph",save_id=shape,graph=invalid,error=True)
        assert call("get_shader_graph",save_id=shape)==g6 and not call("get_app_state")["project_changed"]
    call("project_action",action="open",path=saved["path"])
    assert call("get_shader_graph",save_id=shape)==g6
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    stable=call("get_app_state")
    for selected in ([],[6,6],[0],[1.5],[999],[6,8]):
        call("duplicate_shader_graph_nodes",save_id=shape,node_ids=selected,error=True)
        assert call("get_shader_graph",save_id=shape)==g6 and call("get_app_state")==stable
    duplicated=call("duplicate_shader_graph_nodes",save_id=shape,node_ids=[7,6])
    assert duplicated.pop("duplicated")==[{"from":6,"to":9},{"from":7,"to":10}]
    duplicate_graph=dict(gradient6,nodes=gradient6["nodes"]+[
        node(9,"smoothstep",[3,4,3]),node(10,"combine_rgb",[5,5,9])])
    assert duplicated==dict(g6,graph=duplicate_graph)
    assert call("get_app_state")["selected_save_ids"]==stable["selected_save_ids"]
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    call("history_action",action="undo")
    assert call("get_shader_graph",save_id=shape)==g6
    call("history_action",action="redo")
    assert call("get_shader_graph",save_id=shape)==duplicated
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert call("get_shader_graph",save_id=shape)==duplicated
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    v3=graph(3,[scalar(1,1),scalar(2,2),node(3,"divide",[1,2])],{"roughness":3})
    for previous in (equal,checker2,v3,gradient4,uniform):
        committed=call("set_shader_graph",save_id=shape,graph=previous)
        if previous["version"]==2:
            call("duplicate_shader_graph_nodes",save_id=shape,node_ids=[1],error=True)
            assert call("get_shader_graph",save_id=shape)==committed
        source_id=2 if previous["version"]==2 else 1
        copied=call("duplicate_shader_graph_nodes",save_id=shape,node_ids=[source_id])
        source_node=next(n for n in previous["nodes"] if n["id"]==source_id)
        new_id=min(set(range(1,129))-{n["id"] for n in previous["nodes"]})
        assert copied.pop("duplicated")==[{"from":source_id,"to":new_id}]
        assert copied==dict(committed,graph=dict(previous,nodes=previous["nodes"]+[dict(source_node,id=new_id)]))
        call("history_action",action="undo")
        assert call("get_shader_graph",save_id=shape)==committed
    call("set_shader_graph",save_id=shape,graph=duplicate_graph)
    assert call("get_shader_graph",save_id=shape)==duplicated
    print("native material graph duplicate nodes exact outputs, rendering, history and versions 1-6 passed")
    uniform7=graph(7,[color(1,[1,0,0]),scalar(2,.25),node(3,"hue_shift",[1,2]),
        scalar(4,.5),node(5,"hsv_saturation",[3,4]),node(6,"red",[5])],{"tint":5,"roughness":6})
    u7=call("set_shader_graph",save_id=shape,graph=uniform7)
    assert u7["graph"]==uniform7 and u7["outputs"]=={"tint":[.75,1,.5],"roughness":.75}
    u7_images={mode:render(camera,mode) for mode in modes}
    old_uniform7=graph(1,[color(1,[.75,1,.5]),scalar(2,.75)],{"tint":1,"roughness":2})
    call("set_shader_graph",save_id=shape,graph=old_uniform7)
    assert {mode:render(camera,mode) for mode in modes}==u7_images

    call("set_shader_graph",save_id=shape,graph=gradient4)
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    old_checker7=graph(2,[{"id":1,"op":"uv_checker","cells":3},color(2,[1,0,0]),color(3,[0,1,1]),
        node(4,"mix",[2,3,1])],{"tint":4})
    c2h=call("set_shader_graph",save_id=shape,graph=old_checker7)
    c7_images={mode:render(camera,mode) for mode in modes}
    checker7=graph(7,[{"id":1,"op":"uv_checker","cells":3},scalar(2,.5),node(3,"multiply",[1,2]),
        color(4,[1,0,0]),node(5,"hue_shift",[4,3])],{"tint":5})
    c7=call("set_shader_graph",save_id=shape,graph=checker7)
    assert c7["graph"]==checker7 and c7["outputs"]==c2h["outputs"]
    assert {mode:render(camera,mode) for mode in modes}==c7_images
    assert all(c7_images[mode]!=u7_images[mode] for mode in modes)
    gradient7=graph(7,[color(1,[1,.5,.5]),color(2,[.5,.5,1]),scalar(3,2),
        node(4,"hsv_saturation",[1,3]),node(5,"hsv_saturation",[2,3]),scalar(6,0),
        {"id":7,"op":"uv_gradient","axis":"v","steps":8,"inputs":[4,5]}],{"tint":7,"metallic":6})
    g7=call("set_shader_graph",save_id=shape,graph=gradient7)
    assert g7["graph"]==gradient7 and g7["outputs"]==g4["outputs"]
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    assert all(gradient_images[mode]!=c7_images[mode] for mode in modes)
    call("history_action",action="undo")
    assert call("get_shader_graph",save_id=shape)==c7
    call("history_action",action="redo")
    assert call("get_shader_graph",save_id=shape)==g7
    saved=call("project_action",action="save")
    old_state=call("get_app_state")
    for invalid in (dict(uniform7,version=6),dict(old_uniform7,version=7),
        graph(7,[color(1,[1.5,0,0]),scalar(2,.5),node(3,"hue_shift",[1,2])],{"tint":3}),
        graph(7,[color(1,[1,0,0]),scalar(2,-.5),node(3,"hsv_saturation",[1,2])],{"tint":3}),
        graph(7,[scalar(1,.5),node(2,"hue_shift",[1,1])],{"tint":2})):
        call("set_shader_graph",save_id=shape,graph=invalid,error=True)
        assert call("get_shader_graph",save_id=shape)==g7 and call("get_app_state")==old_state
    call("project_action",action="open",path=saved["path"])
    assert call("get_shader_graph",save_id=shape)==g7
    assert {mode:render(camera,mode) for mode in modes}==gradient_images
    hsv_file=folder/"hsv.migraph"
    result=call("export_shader_graph",save_id=shape,output_path=str(hsv_file))
    assert result["version"]==7 and json.loads(hsv_file.read_bytes())==gradient7
    other_graph=call("get_shader_graph",save_id=other)
    imported7=call("import_shader_graph",save_id=other,path=str(hsv_file))
    assert imported7.pop("changed") and imported7==dict(g7,save_id=other)
    call("history_action",action="undo")
    assert call("get_shader_graph",save_id=other)==other_graph
    assert call("get_shader_graph",save_id=shape)==g7
    legacy_recording=False
    light=call("create_object",type="point_light",name="kelvin swatch",values={"LIGHT_STRENGTH":0})["save_id"]
    samples={1000:(255,8,0),2700:(255,114,26),3200:(255,141,50),4123.5:(255,183,105),
             6500:(255,255,255),8000:(194,215,255),20000:(103,144,255)}
    swatches={}
    native_colors={}
    def temperature(k):
        return graph(9,[scalar(1,k),node(2,"color_temperature",[1])],{"tint":2})
    for kelvin,expected in samples.items():
        actual=call("set_light_temperature",save_id=light,kelvin=kelvin)["color"]
        assert tuple(int(actual[i:i+2],16) for i in (1,3,5))==expected,(kelvin,actual,expected)
        rgb=[v/255 for v in expected]
        native_colors[kelvin]=rgb
        call("select_timelines",save_ids=[other])
        uniform9=temperature(kelvin)
        u9=call("set_shader_graph",save_id=shape,graph=uniform9)
        assert u9["graph"]==uniform9 and u9["outputs"]=={"tint":rgb}
        swatches[kelvin]={mode:render(camera,mode) for mode in modes}
        call("set_shader_graph",save_id=shape,graph=graph(1,[color(1,rgb)],{"tint":1}))
        assert {mode:render(camera,mode) for mode in modes}==swatches[kelvin]
    assert all(swatches[3200][mode]!=swatches[8000][mode] for mode in modes)
    for spatial,version in (
        ({"id":5,"op":"uv_gradient","axis":"v","steps":8,"inputs":[2,4]},4),
        ({"id":5,"op":"uv_stripes","axis":"u","cells":4,"inputs":[2,4]},8),
    ):
        reference=graph(version,[color(2,native_colors[3200]),color(4,native_colors[8000]),spatial],{"tint":5})
        previous=call("set_shader_graph",save_id=shape,graph=reference)
        expected_images={mode:render(camera,mode) for mode in modes}
        thermal=graph(9,[scalar(1,3200),node(2,"color_temperature",[1]),
                         scalar(3,8000),node(4,"color_temperature",[3]),spatial],{"tint":5})
        committed=call("set_shader_graph",save_id=shape,graph=thermal)
        assert committed["graph"]==thermal and committed["outputs"]==previous["outputs"]
        assert {mode:render(camera,mode) for mode in modes}==expected_images
        assert all(expected_images[mode]!=swatches[3200][mode] and expected_images[mode]!=swatches[8000][mode] for mode in modes)
        call("history_action",action="undo")
        assert call("get_shader_graph",save_id=shape)==previous
        assert {mode:render(camera,mode) for mode in modes}==expected_images
        call("history_action",action="redo")
        assert call("get_shader_graph",save_id=shape)==committed
    saved=call("project_action",action="save")
    clean=call("get_app_state")
    for invalid in (temperature(999),temperature(20001),dict(temperature(6500),version=8),
        graph(9,[scalar(1,1)],{}),graph(9,[color(1,[1,1,1]),node(2,"color_temperature",[1])],{"tint":2}),
        graph(9,[scalar(1,6500),node(2,"color_temperature",[1])],{"roughness":2})):
        call("set_shader_graph",save_id=shape,graph=invalid,error=True)
        assert call("get_shader_graph",save_id=shape)==committed and call("get_app_state")==clean
    assert call("set_shader_graph",save_id=shape,graph=thermal)==committed and call("get_app_state")==clean
    call("project_action",action="open",path=saved["path"])
    assert call("get_shader_graph",save_id=shape)==committed
    assert {mode:render(camera,mode) for mode in modes}==expected_images
    thermal_file=folder/"temperature.migraph"
    assert call("export_shader_graph",save_id=shape,output_path=str(thermal_file))["version"]==9
    assert json.loads(thermal_file.read_bytes())==thermal
    old=call("get_shader_graph",save_id=other)
    imported=call("import_shader_graph",save_id=other,path=str(thermal_file))
    assert imported.pop("changed") and imported==dict(committed,save_id=other)
    call("history_action",action="undo")
    assert call("get_shader_graph",save_id=other)==old
    print("V9 color temperature graph exact native Kelvin, uniform and spatial renders, history and reuse passed",flush=True)
print("HSV material graph V7 exact uniform/checker/gradient native render parity, history, persistence and reuse passed")
print("scalar range graph V6 exact uniform/checker/gradient native render parity, history and persistence passed")
print("RGB channel graph V5 exact uniform/checker/gradient native render parity, history and persistence passed")
assert len(legacy_manifest)==50
legacy_out=os.environ.get("MINEIMATOR_GRAPH_LEGACY_OUT")
legacy_reference=os.environ.get("MINEIMATOR_GRAPH_LEGACY_REFERENCE")
if legacy_out:
    Path(legacy_out).write_text(json.dumps(legacy_manifest,indent=2),encoding="utf-8")
if legacy_reference:
    assert legacy_manifest==json.loads(Path(legacy_reference).read_text(encoding="utf-8")), "legacy V1-7 native RGBA digests changed"
print("native V1-7 legacy RGBA reference",len(legacy_manifest),"verified" if legacy_reference else "captured",flush=True)
