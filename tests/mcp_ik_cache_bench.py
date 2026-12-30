import argparse
import base64
import json
import pathlib
import statistics
import tempfile
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--rigs", type=int, default=12)
opts = parser.parse_args()
assert 8 <= opts.rigs <= 32
url = f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0


def call(name, /, *, raw=False, **args):
    global rid
    rid += 1
    req = urllib.request.Request(url, json.dumps({
        "jsonrpc": "2.0", "id": rid, "method": "tools/call",
        "params": {"name": name, "arguments": args}
    }).encode(), headers={"Content-Type": "application/json", "Accept": "application/json"})
    with opener.open(req, timeout=180) as response:
        reply = json.load(response)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name,args,result)
    return result if raw else json.loads(result["content"][0]["text"])


def scene():
    return {t["save_id"]: t for t in call("list_timelines")["timelines"]}


def pos(sid):
    return call("get_timeline", save_id=sid)["world_pos"]


def add(a,b):
    return [x+y for x,y in zip(a,b)]


def key(sid, frame, xyz):
    call("set_timeline_values", save_id=sid, frame=frame,
         values={"POS_X":xyz[0],"POS_Y":xyz[1],"POS_Z":xyz[2],"TRANSITION":"linear"})


def sample(reference, marker=0, extra=0, **qa):
    result = call("set_playback", marker=marker, playing=False,
                  qa_ik_reference=reference, qa_ik_extra_matrix_passes=extra, **qa)
    assert result["native_ns"] > 0 and result["ik_calls"] > 0 and result["ik_ns"] > 0, result
    assert 0 <= result["ik_solves"] <= result["ik_calls"], result
    return result


def warm(reference, marker=0):
    for _ in range(4):
        sample(reference,marker,2)


def render(camera, frame):
    reply = call("render_camera_frame", raw=True, camera_save_id=camera, frame=frame,
                 renderer="standard", width=320, height=180, samples=2)
    png = base64.b64decode(reply["content"][1]["data"], validate=True)
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    return png


assert call("get_app_state")["assets_ready"]
with tempfile.TemporaryDirectory(prefix="minions-ik-cache-") as tmp:
    call("project_action",action="new",name="ik cache",folder=str(pathlib.Path(tmp)/"scene"))
    camera = call("create_object", type="camera", name="qa camera")["save_id"]
    call("camera_look_at",save_id=camera,pos=[-200,0,36],target=[0,0,12])
    call("set_environment",ground_show=False,sky_clouds_show=False,fog_show=False,sky_time=45)
    rigs = []
    for n in range(opts.rigs):
        base = [0, (n%6-2.5)*23, (n//6)*36]
        root = call("create_object", type="controller", name=f"rig {n}",
                    values={"POS_X":base[0],"POS_Y":base[1],"POS_Z":base[2]})["save_id"]
        previous = scene()
        char = call("create_object",type="character",name=f"character {n}",parent_save_id=root)["save_id"]
        parts=[sid for sid in scene() if sid not in previous and sid != char]
        limb=next(sid for sid in parts if call("configure_ik",save_id=sid)["ik_supported"])
        origin=pos(limb)
        endpoint=add(origin,[2,3,-6])
        polepos=add(origin,[8,-5,-2])
        target=call("create_object",type="controller",name=f"target {n}",
                    values={"POS_X":endpoint[0],"POS_Y":endpoint[1],"POS_Z":endpoint[2]})["save_id"]
        pole=call("create_object",type="controller",name=f"pole {n}",
                  values={"POS_X":polepos[0],"POS_Y":polepos[1],"POS_Z":polepos[2]})["save_id"]
        blend=(.25,.5,.75,1,0)[n%5]
        modifier=call("configure_ik",save_id=limb,frame=0,ik_target_save_id=target,
                      ik_target_angle_save_id=pole,ik_blend=blend,ik_angle_offset=0)["ik_modifier_save_id"]
        assert modifier
        rigs.append((root,limb,modifier,target,pole,base,endpoint,polepos))

    warm(True)
    reference_png=render(camera,0)
    warm(False)
    assert render(camera,0)==reference_png
    groups={True:[],False:[]}
    expected=None
    for reference in (True,False,False,True,False,True,True,False):
        warm(reference)
        batch=[sample(reference,0,8) for _ in range(4)]
        for item in batch:
            expected=item["digest"] if expected is None else expected
            assert item["digest"]==expected, (reference,item,expected)
        groups[reference].extend(batch)
    stats={}
    for reference, batch in groups.items():
        stats["reference" if reference else "optimized"]={
            "native_median_ns":statistics.median(x["native_ns"] for x in batch),
            "ik_median_ns":statistics.median(x["ik_ns"] for x in batch),
            "calls":sum(x["ik_calls"] for x in batch),
            "solves":sum(x["ik_solves"] for x in batch),
        }
    print("static IK ABBA",json.dumps(stats,sort_keys=True),flush=True)
    assert stats["reference"]["solves"]>0
    assert stats["optimized"]["solves"]<stats["reference"]["solves"]*.25, stats

    warm(False)
    assert sample(False,0,2)["digest"]==expected
    geometry_args={"qa_ik_geometry_limb":rigs[0][1],"qa_ik_geometry_delta":1}
    altered=sample(False,0,3,**geometry_args)
    assert altered["ik_solves"]>0 and altered["digest"]!=expected, altered
    warm(False)
    assert sample(False,0,2)["digest"]==expected
    reference_geometry=sample(True,0,3,**geometry_args)
    assert reference_geometry["digest"]==altered["digest"], (reference_geometry,altered)
    warm(False)
    assert sample(False,0,2)["digest"]==expected
    warm(True)
    assert sample(True,0,2)["digest"]==expected

    for n,(root,limb,modifier,target,pole,base,endpoint,polepos) in enumerate(rigs):
        if n%4==0:
            key(target,20,add(endpoint,[1,-3,2]))
            key(pole,20,add(polepos,[-10,12,1]))
        elif n%4==1:
            call("set_timeline_values",save_id=root,frame=20,
                 values={"POS_X":base[0]+3,"POS_Y":base[1]+2,"POS_Z":base[2],
                         "ROT_Z":17,"TRANSITION":"linear"})
        elif n%4==2:
            call("configure_ik",save_id=limb,frame=20,ik_blend=.6,ik_angle_offset=30)
        else:
            call("configure_ik",save_id=limb,frame=40,ik_target_save_id="none")
    markers=[0,1,3,5,9,10,15,20,20,10,0,25,40,40,0]

    def sweep(reference):
        warm(reference)
        hashes=[sample(reference,frame)["digest"] for frame in markers]
        pngs=[render(camera,frame) for frame in (0,10,20,40)]
        return hashes,pngs

    reference=sweep(True)
    assert len(set(reference[0]))>3 and len(set(reference[1]))>1
    optimized=sweep(False)
    assert reference[0]==optimized[0], [(f,a,b) for f,a,b in zip(markers,reference[0],optimized[0]) if a!=b]
    assert reference[1]==optimized[1]

    modifier=rigs[0][2]
    call("set_timeline_flags",save_id=modifier,hide=True)
    warm(True,10)
    hidden_reference=sample(True,10)
    hidden_png=render(camera,10)
    warm(False,10)
    assert sample(False,10)["digest"]==hidden_reference["digest"]
    assert render(camera,10)==hidden_png
    assert call("history_action", action="undo")["ok"]
    warm(True,10)
    restored_reference=sample(True,10)
    restored_png=render(camera,10)
    warm(False,10)
    assert sample(False,10)["digest"]==restored_reference["digest"]
    assert render(camera,10)==restored_png
    assert restored_reference["digest"]!=hidden_reference["digest"]

print("native IK cache: static fractional ABBA, solver recomputations, target/pole/parent/blend/angle animation, target clearing and hide undo; exact joints, matrices and rendered PNG parity")
