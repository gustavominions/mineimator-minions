import argparse
import base64
import json
from pathlib import Path
import struct
import tempfile
import urllib.request
import zlib

parser = argparse.ArgumentParser(description="native material graph file reuse regression")
parser.add_argument("--disposable-editor", required=True, type=int, metavar="PORT")
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
rid = 0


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


def material(sid):
    return call("get_shader_graph",save_id=sid)


def imported(sid,path,expected,changed):
    result=call("import_shader_graph",save_id=sid,path=str(path))
    assert result.pop("changed")==changed
    assert result==dict(expected,save_id=sid)
    return result


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-material-reuse-") as tmp:
    root=Path(tmp)
    call("project_action",action="new",name="material-reuse",folder=tmp)
    source=call("create_object",type="cube",name="source")["save_id"]
    target=call("create_object",type="cube",name="target",values={"POS_X":24})["save_id"]
    other=call("create_object",type="cube",name="bystander",values={"POS_Y":24})["save_id"]
    camera=call("create_object",type="camera",name="camera")["save_id"]
    graph={"version":4,"nodes":[{"id":1,"op":"color","value":[1,.25,0]},
              {"id":2,"op":"color","value":[0,.125,1]},
              {"id":3,"op":"uv_gradient","axis":"v","steps":8,"inputs":[1,2]},
              {"id":4,"op":"scalar","value":.25}],"outputs":{"tint":3,"roughness":4}}
    original=call("set_shader_graph",save_id=source,graph=graph)
    empty_target=material(target)
    empty_other=material(other)
    call("select_timelines",save_ids=[other])
    call("project_action",action="save")
    before=call("get_app_state")
    scene=call("list_timelines")
    file=root/"reuse.migraph"
    exported=call("export_shader_graph",save_id=source,output_path=str(file))
    assert exported=={"saved":True,"path":exported["path"],"save_id":source,"version":4,"node_count":4}
    assert Path(exported["path"]).resolve()==file.resolve()
    contents=file.read_bytes()
    assert json.loads(contents)==graph
    assert call("get_app_state")==before and call("list_timelines")==scene
    for sid,path in ((source,file),(source,root/"wrong.json"),(source,root/"missing"/"new.migraph"),
                     (source,Path("relative.migraph")),(other,root/"empty.migraph"),(camera,root/"nonshape.migraph")):
        call("export_shader_graph",save_id=sid,output_path=str(path),error=True)
        assert file.read_bytes()==contents
    assert not (root/"wrong.json").exists() and not (root/"missing").exists()
    assert not (root/"empty.migraph").exists() and not (root/"nonshape.migraph").exists()
    assert call("get_app_state")==before and call("list_timelines")==scene

    applied=imported(target,file,original,True)
    assert material(source)==original and material(other)==empty_other
    assert call("get_app_state")["selected_save_ids"]==before["selected_save_ids"]==[other]
    call("project_action",action="save")
    stable=call("get_app_state")
    assert not stable["project_changed"]
    imported(target,file,original,False)
    invalid_files={
        "malformed.migraph":b"{broken",
        "future.migraph":json.dumps(dict(graph,version=999)).encode(),
        "oversized.migraph":b" "*65537,
        "invalid_utf8.migraph":b"\xff\xfe",
        "wrong.json":contents,
    }
    for name,data in invalid_files.items():
        bad=root/name
        bad.write_bytes(data)
        call("import_shader_graph",save_id=target,path=str(bad),error=True)
        assert material(target)==applied and material(source)==original and call("get_app_state")==stable
    for bad in (root/"nonexistent.migraph",Path("relative.migraph")):
        call("import_shader_graph",save_id=target,path=str(bad),error=True)
    call("import_shader_graph",save_id=camera,path=str(file),error=True)
    assert call("get_app_state")==stable
    call("history_action",action="undo")
    assert material(target)==empty_target and material(source)==original
    call("history_action",action="redo")
    assert material(target)==applied and material(source)==original
    saved=call("project_action",action="save")
    call("project_action",action="open",path=saved["path"])
    assert material(target)==applied and material(source)==original and material(other)==empty_other
    call("set_shader_graph",save_id=target,graph=None)
    assert material(source)==original
    imported(target,file,original,True)
    assert material(target)==applied and material(source)==original and file.read_bytes()==contents
print("native material graph snapshot file canonical export, strict import, independent history and persistence passed")
