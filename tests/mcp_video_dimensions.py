import argparse
import base64
import hashlib
import json
from pathlib import Path
import tempfile
import time
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
opts = parser.parse_args()
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def exchange(request):
    body = json.dumps(request).encode()
    req = urllib.request.Request(url,body,headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=180) as response:
        return json.load(response)

def request(name,args):
    global rid
    rid += 1
    return {"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}}

def call(name, /, **args):
    req = request(name,args)
    reply = exchange(req)
    assert reply["id"] == req["id"] and "error" not in reply, reply
    assert not reply["result"].get("isError",False), (name,reply)
    return json.loads(reply["result"]["content"][0]["text"])

def ready():
    deadline = time.monotonic()+180
    while time.monotonic() < deadline:
        state = call("get_app_state")
        if state["assets_ready"] and state["render_queue"]["editor_idle"] and not state["window_state"] and not state["placing"]:
            return state
        time.sleep(.1)
    raise AssertionError(("native idle",state))

def dimensions():
    s = ready()
    return [s["project_video_width"],s["project_video_height"]]

def render(camera):
    req = request("render_camera_frame",{"camera_save_id":camera,"renderer":"quick","width":64,"height":64,"frame":0})
    reply = exchange(req)
    assert reply["id"] == req["id"] and "error" not in reply and not reply["result"].get("isError",False),reply
    data = base64.b64decode(reply["result"]["content"][1]["data"],validate=True)
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    return hashlib.sha256(data).hexdigest()

ready()
with tempfile.TemporaryDirectory(prefix="minions-video-dimension-") as tmp:
    call("project_action",action="new",name="video dimension fixture",folder=tmp)
    camera = call("create_object",type="camera",name="camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[0,-160,80],target=[0,0,0])
    v = call("get_timeline",save_id=camera)["values"]
    call("set_timeline_values",save_id=camera,values={k:round(v.get(k,0)) for k in ("ROT_X","ROT_Z")})
    call("create_object",type="cube",name="cube",values={"RGB_MUL":"#8090A0"})
    saved=call("project_action",action="save")
    assert saved["saved"]
    path=Path(saved["path"])
    original=path.read_text(encoding="utf-8")
    def reopen(initial,locked):
        project=json.loads(original)
        project["project"]["video_width"],project["project"]["video_height"]=initial
        project["project"]["video_keep_aspect_ratio"]=locked
        path.write_text(json.dumps(project,separators=(",",":")),encoding="utf-8")
        assert call("project_action",action="open",path=str(path))["loaded"]
        assert dimensions()==initial
    for case,initial,locked,first,second in (
        ("coalesced_height",[3,2],True,[5,3],[7,4]),
        ("coalesced_width",[2,3],True,[3,5],[4,7]),
        ("additive_height",[3,2],True,[5,3],[7,4]),
        ("unlocked",[3,2],False,[3,4],[3,4]),
    ):
        reopen(initial,locked)
        before=render(camera)
        result=call("qa_video_dimensions",case=case)
        assert result["initial"]==initial and result["first"]==first and result["second"]==second,(case,result)
        assert dimensions()==second
        after=render(camera)
        call("history_action",action="undo")
        assert dimensions()==initial,(case,dimensions(),initial)
        assert render(camera)==before
        call("history_action",action="redo")
        assert dimensions()==second,(case,dimensions(),second)
        assert render(camera)==after
        assert call("project_action",action="save")["saved"]
        savedproject=json.loads(path.read_bytes())["project"]
        assert [savedproject["video_width"],savedproject["video_height"]]==second
        assert savedproject["video_keep_aspect_ratio"]==locked
        assert call("project_action",action="open",path=str(path))["loaded"]
        assert dimensions()==second and render(camera)==after
        print("VIDEO_DIMENSIONS_HISTORY",case,initial,first,second,after,flush=True)
    for case,initial in (("cap_height",[1280,720]),("cap_width",[720,1280])):
        reopen(initial,True)
        before=render(camera)
        result=call("qa_video_dimensions",case=case)
        cap=result["cap"]
        assert isinstance(cap,int) and cap>=1280
        small=int(cap*720/1280+.5)
        expected=[cap,small] if case=="cap_height" else [small,cap]
        assert result["initial"]==initial and result["first"]==expected and result["second"]==initial,(case,result,expected)
        assert dimensions()==initial and render(camera)==before
        assert call("project_action",action="save")["saved"]
        print("VIDEO_DIMENSIONS_CAP",case,cap,expected,flush=True)

print("native video dimensions: aspect limit, coalesced undo and redo, additive and unlocked edits, exact save/reopen and PNG")
