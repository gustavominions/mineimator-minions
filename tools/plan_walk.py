import argparse
import hashlib
import http.client
import json
import math
import os
from pathlib import Path
import sys

MAX_REPLY = 16 * 1024 * 1024
TOL = .005
GEOMETRY_TOL = 1e-5

ROOT = ((0,0,0,0),(2,-.15,.3,-.15),(5,-.5,1.6,-.55),(10,0,4,-.7),
        (15,.5,8,-.6),(20,0,12,-.7),(25,-.4,14.6,-.5),(30,0,16,0))
FEET = (
    ((0,0,0),(2,0,0),(5,3.5,2),(8,6.5,1),(10,8,0),(20,8,0),
     (22,9.5,.8),(25,12,2),(28,15,1),(30,16,0)),
    ((0,0,0),(10,0,0),(12,3,1),(15,8,2),(18,13,1),(20,16,0),(30,16,0)))
GESTURE = ((0,0,0,0),(5,-12,3,-2),(10,-4,4,0),(15,12,4,2),
           (20,6,3,0),(25,-8,2,-2),(30,0,0,0))


def require(ok, message):
    if not ok:
        raise ValueError(message)


def canonical(n):
    require(math.isfinite(n) and abs(n) < 1e6, "position or rotation outside bounded plan")
    n = float(f"{n:.5f}")
    return int(n) if n.is_integer() else n


def vec(value):
    require(isinstance(value, list) and len(value) == 3 and
            all(type(n) in (int, float) and math.isfinite(n) and abs(n) < 1e6 for n in value),
            "invalid native coordinate")
    return value


def add(a, b):
    return [x+y for x,y in zip(a,b)]


def sub(a, b):
    return [x-y for x,y in zip(a,b)]


def cross(a,b):
    return [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]]


def pos_values(p):
    return dict(zip(("POS_X","POS_Y","POS_Z"), (canonical(n) for n in p)))


def fingerprint(obj):
    return hashlib.sha256(json.dumps(obj, sort_keys=True, separators=(",",":"), allow_nan=False).encode()).hexdigest()


def interpolate(rows, frame):
    for (a,v), (b,w) in zip(rows, rows[1:]):
        if a <= frame <= b:
            t = (frame-a)/(b-a)
            return [x+(y-x)*t for x,y in zip(v,w)]
    raise ValueError("sample outside keyframe interval")


def native_get(port):
    rid = 0
    headers = {"Content-Type":"application/json", "Accept":"application/json"}
    token = os.environ.get("MINEIMATOR_MCP_TOKEN")
    if token:
        headers["Authorization"] = "Bearer " + token
    allowed = {"get_app_state","get_timelines","list_timelines","capture_pose","mirror_pose",
               "list_modifiers","configure_ik","list_animation_layers","validate_rig_dag","sample_timeline_motion"}

    def get(name, **args):
        nonlocal rid
        require(name in allowed, "unsupported read-only native request")
        require(name != "mirror_pose" or args.get("apply") is False, "pose application is not allowed")
        require(name != "configure_ik" or set(args) == {"save_id"}, "IK mutation is not allowed")
        rid += 1
        request = json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                              "params":{"name":name,"arguments":args}},allow_nan=False).encode()
        conn = http.client.HTTPConnection("127.0.0.1",port,timeout=180)
        try:
            conn.request("POST","/mcp",request,headers)
            response = conn.getresponse()
            require(response.status == 200, f"native editor returned http {response.status}")
            data = response.read(MAX_REPLY+1)
            require(len(data) <= MAX_REPLY, "native response too large")
        finally:
            conn.close()
        reply = json.loads(data)
        require(reply.get("id") == rid and reply.get("jsonrpc") == "2.0" and "error" not in reply,
                "invalid native response")
        result = reply["result"]
        content = result["content"]
        require(len(content) == 1 and content[0]["type"] == "text", "invalid native text response")
        require(not result.get("isError"), f"{name}: {content[0].get('text','native request failed')}")
        answer = json.loads(content[0]["text"])
        require(isinstance(answer,dict), "invalid native metadata")
        return answer

    return get


def plan(args):
    require(1 <= args.port <= 65535, "invalid loopback port")
    require(0 <= args.start_frame <= 1000000 and args.step_frames in (10,20,30) and
            1 <= args.settle_frames <= 12, "invalid bounded walk timing")
    require(math.isfinite(args.ground_z) and abs(args.ground_z)<1e5 and
            math.isfinite(args.distance) and 4 <= args.distance <= 32,
            "invalid ground reference or requested distance")
    require(canonical(args.ground_z)==args.ground_z and canonical(args.distance)==args.distance,
            "ground and distance must fit native five-decimal precision")
    parts = {"body":args.body,"left_arm":args.left_arm,"right_arm":args.right_arm,
             "left_leg":args.left_leg,"right_leg":args.right_leg}
    legs = [args.left_leg,args.right_leg]
    feet = [args.left_sole,args.right_sole]
    targets = [args.left_target,args.right_target]
    poles = [args.left_pole,args.right_pole]
    axes = [args.axis_x,args.axis_y,args.axis_z]
    ids = [args.rig,*parts.values(),*feet,*targets,*poles,*axes]
    require(len(set(ids))==len(ids) and all(0<len(k)<=256 and k.strip()==k for k in ids),
            "all rig, part, sole, control and axis ids must be distinct and nonempty")
    get = native_get(args.port)

    def snapshot():
        app = get("get_app_state")
        require(app["assets_ready"] and not app["timeline_playing"] and not app["window_state"] and
                not app["placing"] and app["timeline_marker"] == args.start_frame and
                app.get("project_file"), "open a saved, idle calibrated rig at the requested integer start frame")
        require(app["world_axes"] == "+X right, +Y forward, +Z up" and
                math.isfinite(app["project_tempo"]) and app["project_tempo"]>0,"unexpected native axis or tempo")
        require(app.get("export",{}).get("state") not in ("starting","running"),"active export")
        detail = get("get_timelines",save_ids=ids,include_keyframes=True,include_children=False,keyframe_limit=2)
        require([r["save_id"] for r in detail["timelines"]]==ids,"unexpected native timeline ids")
        rows = {r["save_id"]:r for r in detail["timelines"]}
        for sid,row in rows.items():
            vec(row["world_pos"])
            require(not row["lock"] and not row["hide"],f"locked or hidden rig/control: {sid}")
            require(row["keyframe_count"] <= 1 and
                    all(k["frame"] in (0,args.start_frame) and not k.get("channel_curves") for k in row["keyframes"]),
                    f"existing animation is not a neutral prepared track: {sid}")
        native_pose = get("capture_pose",save_id=args.rig)["pose"]
        require(native_pose["model"]=="human" and set(parts).issubset(native_pose["parts"]),
                "only the calibrated native human model is supported")
        mapping = get("mirror_pose",save_id=args.rig,pose=native_pose,apply=False)["part_save_ids"]
        require(all(mapping.get(k)==sid for k,sid in parts.items()),"explicit ids do not match native human rig parts")
        modifiers = {sid:get("list_modifiers",save_id=sid)["modifiers"] for sid in ids}
        ik = [get("configure_ik",save_id=sid) for sid in legs]
        for i,leg in enumerate(legs):
            info = ik[i]
            require(info["ik_supported"] and info["ik_blend"]==1 and info["ik_angle_offset"]==0 and
                    info["ik_target_save_id"]==targets[i] and info["ik_pole_save_id"]==poles[i] and
                    not info["bend_ik_target_save_id"] and len(info["ik_solved_joints_world"])==3,
                    f"full-blend, explicit target and pole calibration required: {leg}")
            require(len(modifiers[leg])==1 and modifiers[leg][0]["save_id"]==info["ik_modifier_save_id"] and
                    not modifiers[leg][0]["hide"] and not modifiers[leg][0]["lock"],f"unsupported extra modifiers: {leg}")
        require(all(not modifiers[sid] for sid in ids if sid not in legs),"unsupported extra modifier on rig/control")
        mod_ids=[info["ik_modifier_save_id"] for info in ik]
        mod_rows=get("get_timelines",save_ids=mod_ids,include_keyframes=True,include_children=False,keyframe_limit=2)["timelines"]
        require([m["save_id"] for m in mod_rows]==mod_ids and all(m["keyframe_count"]<=1 and
                all(k["frame"] in (0,args.start_frame) and not k.get("channel_curves") for k in m["keyframes"]) for m in mod_rows),
                "IK configuration must be a constant prepared stance")
        layer = get("list_animation_layers",include_keys=False)
        require(not any(t["target"] in ids for t in layer["tracks"]),"unsupported active or dormant animation layer on planned rig")
        require(get("validate_rig_dag")["valid"],"invalid native constraint dependency graph")
        return {"app":app,"scene":get("list_timelines"),"rows":rows,"pose":native_pose,"ik":ik,
                "modifiers":modifiers,"modifier_rows":mod_rows,"layers":layer}

    before = snapshot()
    rows = before["rows"]
    p = lambda sid: vec(rows[sid]["world_pos"])
    base = p(args.rig)
    require("parent_save_id" not in rows[args.rig] and
            all("parent_save_id" not in rows[sid] for sid in targets+poles),
            "rig and target/pole controls must be unparented world-space timelines")
    require(all(rows[sid]["type"].lower() in ("folder","controller") for sid in feet+targets+poles+axes),
            "explicit sole, target, pole and axis ids must be native transform controllers")
    require(all(rows[feet[i]].get("parent_save_id")==legs[i] for i in range(2)) and
            all(rows[sid].get("parent_save_id")==args.rig for sid in axes) and
            all(rows[sid].get("parent_save_id")==args.rig for sid in legs),
            "sole/basis/leg hierarchy does not match the calibrated rig")
    for i,sid in enumerate(axes):
        axis = [1 if n==i else 0 for n in range(3)]
        require(math.dist(sub(p(sid),base),axis)<GEOMETRY_TOL,"root basis markers must be local unit axes with identity world orientation and scale")
    require(abs(base[2]-(args.ground_z-.25))<GEOMETRY_TOL,"calibrate root a quarter unit below reference stance")
    for name in ("body","left_arm","right_arm"):
        require(math.dist(vec(before["pose"]["parts"][name]["rotation"]),[0,0,0])<GEOMETRY_TOL,
                f"neutral starting rotation required: {name}")
    joints = [[vec(j) for j in info["ik_solved_joints_world"]] for info in before["ik"]]
    lengths=[]
    offsets=[]
    neutral=[]
    for i in range(2):
        hip,knee,end = joints[i]
        start = p(targets[i])
        lengths.append([math.dist(hip,knee),math.dist(knee,end)])
        offsets.append(sub(hip,base))
        neutral.append(start)
        require(all(abs(n-6)<TOL for n in lengths[i]) and
                math.dist(end,start)<TOL and math.dist(p(feet[i]),end)<GEOMETRY_TOL,
                f"native six-plus-six leg and attached sole calibration failed: {legs[i]}")
        require(abs(start[2]-args.ground_z)<GEOMETRY_TOL and
                abs(start[1]-base[1])<GEOMETRY_TOL and abs(abs(start[0]-base[0])-2)<GEOMETRY_TOL and
                math.dist(offsets[i],[start[0]-base[0],0,12])<GEOMETRY_TOL,
                f"stance does not match sampled native geometry: {legs[i]}")
        require(math.dist(p(poles[i]),[start[0]+.1,base[1]+6,args.ground_z+6])<GEOMETRY_TOL,
                f"calibrate explicit forward knee pole: {poles[i]}")
    require(abs(neutral[0][0]+neutral[1][0]-2*base[0])<GEOMETRY_TOL,"legs must be on opposite sides")
    samples = get("sample_timeline_motion",save_ids=ids,frames=[args.start_frame,args.start_frame+1],
                  speed_spike_threshold=0,jerk_spike_threshold=0)
    require(samples["frame_count"]==2 and [t["save_id"] for t in samples["timelines"]]==ids,"invalid native sample identities")
    for row in samples["timelines"]:
        require([s["frame"] for s in row["samples"]]==[args.start_frame,args.start_frame+1],"invalid native sample timing")
        require(all(math.dist(vec(s["world_pos"]),p(row["save_id"]))<GEOMETRY_TOL for s in row["samples"]),
                f"prepared rig is not stationary: {row['save_id']}")
    require(all(math.dist(vec(s["rot"]),[0,0,0])<GEOMETRY_TOL for s in samples["timelines"][0]["samples"]),
            "native root rotation must be neutral")

    scale = args.distance/16
    frame = lambda phase: args.start_frame+phase*args.step_frames//10
    end = frame(30)+args.settle_frames

    def finish(path):
        return path+[(end,path[-1][1])]

    def keys(path, fn):
        return [{"frame":f,"values":fn(v)|{"TRANSITION":"linear"}} for f,v in path]

    root = finish([(frame(f),[canonical(n) for n in add(base,[x,y*scale,z])]) for f,x,y,z in ROOT])
    foot = [finish([(frame(f),[canonical(n) for n in add(neutral[i],[0,y*scale,z])])
                    for f,y,z in FEET[i]]) for i in range(2)]
    pole = [finish([(frame(f),[canonical(n) for n in add(p(poles[i]),[x,y*scale,0])])
                    for f,x,y,z in ROOT]) for i in range(2)]
    gesture = finish([(frame(f),[arm,pitch,roll]) for f,arm,pitch,roll in GESTURE])
    operations = [
        {"save_id":args.rig,"keyframes":keys(root,pos_values)},
        {"save_id":args.left_arm,"keyframes":keys(gesture,lambda v:{"ROT_X":v[0]})},
        {"save_id":args.right_arm,"keyframes":keys(gesture,lambda v:{"ROT_X":-v[0]})},
        {"save_id":args.body,"keyframes":keys(gesture,lambda v:{"ROT_X":v[1],"ROT_Z":v[2]})}]
    for i in range(2):
        operations.append({"save_id":targets[i],"keyframes":keys(foot[i],pos_values)})
        operations.append({"save_id":poles[i],"keyframes":keys(pole[i],pos_values)})

    predicted=[]
    for f in range(args.start_frame,end+1):
        origin = interpolate(root,f)
        row = {"frame":f,"root":origin,"legs":[]}
        for i in range(2):
            hip = add(origin,offsets[i])
            target = interpolate(foot[i],f)
            knee_pole = interpolate(pole[i],f)
            reach = math.dist(hip,target)
            minimum = abs(lengths[i][0]-lengths[i][1])
            maximum = sum(lengths[i])
            pole_offset = math.dist([0,0,0],cross(sub(target,hip),sub(knee_pole,hip)))/max(reach,GEOMETRY_TOL)
            require(minimum+.01<reach<maximum-.01 and pole_offset>1,
                    f"unreachable or degenerate knee plan at frame {f} leg {legs[i]}: distance {reach:.6g}, pole offset {pole_offset:.6g}")
            require(target[2]>=args.ground_z-GEOMETRY_TOL,"planned target below reference plane")
            row["legs"].append({"save_id":legs[i],"hip":hip,"target":target,"pole":knee_pole,
                                "reach":reach,"reach_margin":maximum-reach,"pole_offset":pole_offset})
        require(any(abs(l["target"][2]-args.ground_z)<GEOMETRY_TOL for l in row["legs"]),
                f"no planned support at sampled frame {f}")
        predicted.append(row)

    support=[]
    for i,a,b,dy in ((1,0,10,0),(0,10,20,8),(1,20,30,16),(0,30,30,16)):
        last = end if b==30 else frame(b)
        target = [canonical(n) for n in add(neutral[i],[0,dy*scale,0])]
        require(all(math.dist(interpolate(foot[i],f),target)<GEOMETRY_TOL for f in range(frame(a),last+1)),
                "internal support plan mismatch")
        support.append({"sole_save_id":feet[i],"leg_save_id":legs[i],"start_frame":frame(a),
                        "end_frame":last,"target":target,"max_endpoint_error":TOL,
                        "max_sampled_world_pivot_drift":TOL})
    require(snapshot()==before,"native project changed during read-only planning; discard plan")
    return {"version":1,"kind":"native_human_grounded_approach","read_only":True,
            "project_file":before["app"]["project_file"],"rig_save_id":args.rig,
            "scene_fingerprint":fingerprint(before),"tempo":before["app"]["project_tempo"],
            "start_frame":args.start_frame,"approach_end_frame":frame(30),"end_frame":end,
            "distance":args.distance,"ground_z":args.ground_z,"leg_lengths":lengths,
            "legs":legs,"soles":feet,"targets":targets,"poles":poles,"support_windows":support,
            "keyframe_tracks":operations,"predicted_integer_samples":predicted,
            "limits":"calibrated native human only; sampled target reach and pivot-support intent, not observed motion, continuous contact, collision, biomechanics or aesthetic quality; apply and review in an owned disposable copy"}


def main():
    parser = argparse.ArgumentParser(description="plan a grounded native human approach without editing the project")
    parser.add_argument("--port",required=True,type=int)
    parser.add_argument("--output",required=True,type=Path)
    for field in ("rig","body","left-arm","right-arm","left-leg","right-leg","left-sole","right-sole",
                  "left-target","right-target","left-pole","right-pole","axis-x","axis-y","axis-z"):
        parser.add_argument("--"+field,required=True)
    parser.add_argument("--start-frame",required=True,type=int)
    parser.add_argument("--step-frames",type=int,default=10)
    parser.add_argument("--settle-frames",type=int,default=6)
    parser.add_argument("--distance",required=True,type=float)
    parser.add_argument("--ground-z",required=True,type=float)
    args=parser.parse_args()
    try:
        require(args.output.parent.is_dir() and not os.path.lexists(args.output),"choose a fresh output file under an existing parent")
        result=plan(args)
        data=json.dumps(result,indent=2,allow_nan=False)+"\n"
        with args.output.open("x",encoding="utf-8") as stream:
            stream.write(data)
    except (ValueError,KeyError,TypeError,OSError,http.client.HTTPException) as error:
        print(error,file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
