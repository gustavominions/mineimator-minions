import argparse
import json
from pathlib import Path
import tempfile
import urllib.request


parser = argparse.ArgumentParser(description="native render capability metadata regression for a disposable editor")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


def call(name, /, *, error=False, **args):
    global rid
    rid += 1
    data = json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args},
    }).encode()
    req = urllib.request.Request(url, data, headers={"Content-Type": "application/json", "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=60) as response:
        result = json.load(response)
    assert "error" not in result, result
    result = result["result"]
    assert result.get("isError", False) == error, (name, args, result)
    if not error:
        return json.loads(result["content"][0]["text"])
    return result


def tool_schemas():
    data=json.dumps({"jsonrpc":"2.0","id":8001,"method":"tools/list","params":{}}).encode()
    req=urllib.request.Request(url,data,headers={"Content-Type":"application/json","Accept":"application/json"})
    with urllib.request.urlopen(req,timeout=30) as response:
        result=json.load(response)
    assert "error" not in result,result
    return {tool["name"]:tool["inputSchema"] for tool in result["result"]["tools"]}


def check_range(schema,metadata):
    for key in ("minimum","maximum","default"):
        if key in metadata:
            assert schema[key]==metadata[key],(schema,metadata)


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-render-capabilities-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="capabilities",folder=tmp)
    cam=call("create_object",type="camera",name="shot")["save_id"]
    call("create_object",type="cube",name="subject")
    call("project_action",action="save")
    before=call("get_app_state")
    scene=call("list_timelines")
    caps=call("get_render_capabilities")
    assert caps["renderers"]==["quick","standard","realistic"]
    assert caps["project_width"]==before["project_video_width"] and caps["project_height"]==before["project_video_height"]
    for renderer in ("standard","realistic"):
        selected=caps["selected_presets"][renderer]
        assert selected["loaded"] and selected["supports_renderer"],selected
        opts=selected["stored_settings"]
        assert all(key in opts for key in ("ssao","shadows","glow","aa","shadows_point_buffer_size"))
        if renderer=="realistic":
            assert "samples" in opts and "reflections" in opts and "indirect" in opts
        else:
            assert "samples" not in opts and "motion_blur_quality" in opts
    schemas=tool_schemas()
    operations=caps["operations"]
    for name in ("render_camera_frame","export_image_sequence"):
        props=schemas[name]["properties"]
        for key in ("width","height","samples"):
            check_range(props[key],operations[name][key])
        assert props["renderer"]["enum"]==caps["renderers"]
    preview=operations["render_camera_frame"]
    assert schemas["render_camera_frame"]["properties"]["width"]["default"]==preview["default_width"]
    assert schemas["render_camera_frame"]["properties"]["height"]["default"]==preview["default_height"]
    check_range(schemas["export_image_sequence"]["properties"]["fps"],operations["export_image_sequence"]["fps"])
    compression=operations["export_image_sequence"]["png_compression"]
    check_range(schemas["export_image_sequence"]["properties"]["png_compression"],compression)
    assert compression=={"minimum":0,"maximum":9,"lossless":True,"default_policy":"encoder_default"}
    assert "png_compression" not in schemas["export_video"]["properties"] and "png_compression" not in operations["render_queue_add"]
    queue=operations["render_queue_add"]
    jobs=schemas["render_queue_add"]["properties"]["jobs"]
    assert jobs["maxItems"]==queue["max_jobs"]
    for key in ("width","height","fps","samples","bitrate"):
        check_range(jobs["items"]["properties"][key],queue[key])
    direct=operations["export_video"]
    check_range(schemas["export_video"]["properties"]["fps"],direct["fps"])
    check_range(schemas["export_video"]["properties"]["samples"],direct["samples"])
    assert direct["dimension_policy"]=="project_default_then_round_up_even"
    assert preview["dimension_policy"]=="clamp" and operations["export_image_sequence"]["max_output_frames"]==queue["max_output_frames"]==100000
    for bad in ({"preset":None},{"preset":""},{"preset":"../balanced.mirender"},
                {"preset":"nonexistent1235.mirender"},{"preset":"balanced.mirender/"},
                {"unknown":True}):
        call("get_render_capabilities",error=True,**bad)
    assert call("get_app_state")==before and call("list_timelines")==scene

    names=call("project_action",action="list_presets")["presets"]
    assert "balanced.mirender" in names,names
    balanced=call("get_render_capabilities",preset="balanced.mirender")
    assert balanced["selected_presets"]==caps["selected_presets"]
    candidate=balanced["candidate_preset"]
    assert candidate["standard"]["loaded"] and candidate["realistic"]["loaded"]
    assert candidate["standard"]["supports_renderer"] or candidate["realistic"]["supports_renderer"]
    renderer=next(r for r in ("standard","realistic") if candidate[r]["supports_renderer"])
    call("set_render_settings",preset="balanced.mirender",renderer=renderer)
    selected=call("get_render_capabilities")["selected_presets"][renderer]
    assert selected["preset"]=="balanced.mirender" and selected["stored_settings"]==candidate[renderer]["stored_settings"]
    call("project_action",action="save")
    rendered=call("render_camera_frame",camera_save_id=cam,renderer="quick",width=1,height=1)
    assert rendered["width"]==preview["width"]["minimum"] and rendered["height"]==preview["height"]["minimum"]
    assert rendered["samples"]==1
    options={"output_directory":str(root/"bad"),"camera_save_id":cam,"start_frame":0,"end_frame":1,"renderer":"quick"}
    for invalid in ({"width":operations["export_image_sequence"]["width"]["minimum"]-1},
                    {"fps":operations["export_image_sequence"]["fps"]["maximum"]+1},{"samples":1}):
        call("export_image_sequence",error=True,**dict(options,**invalid))
        assert not (root/"bad").exists()
    assert not call("render_queue_status")["jobs"]
    call("render_queue_add",error=True,jobs=[{"output_path":str(root/"bad.mp4"),"camera_save_id":cam,
         "width":queue["width"]["maximum"]+1,"height":64,"start_frame":0,"end_frame":1,"renderer":"quick"}])
    assert not call("render_queue_status")["jobs"] and not (root/"bad.mp4").exists()
print("render capabilities native stored presets, actual tools schema limits, preview clamp and export validation passed")
