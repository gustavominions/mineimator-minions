import argparse
import hashlib
import http.client
import json
import math
import os
from pathlib import Path
import sys

MAX_REPLY = 16 * 1024 * 1024
EPS = 1e-8


def require(ok,message):
    if not ok:
        raise ValueError(message)


def canonical(n):
    require(math.isfinite(n) and abs(n)<1e6,"camera coordinate outside bounded plan")
    return float(f"{n:.5f}")


def vec(v):
    require(isinstance(v,list) and len(v)==3 and
            all(type(x) in (int,float) and math.isfinite(x) and abs(x)<1e6 for x in v),
            "invalid native spatial coordinate")
    return v


def add(a,b):
    return [x+y for x,y in zip(a,b)]


def sub(a,b):
    return [x-y for x,y in zip(a,b)]


def mul(v,n):
    return [x*n for x in v]


def dot(a,b):
    return sum(x*y for x,y in zip(a,b))


def cross(a,b):
    return [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]]


def unit(v):
    length=math.sqrt(dot(v,v))
    require(math.isfinite(length) and length>EPS,"degenerate camera or subject axis")
    return mul(v,1/length)


def horizontal(v):
    return [v[0],v[1],0]


def native_get(port):
    rid=0
    headers={"Content-Type":"application/json","Accept":"application/json"}
    token=os.environ.get("MINEIMATOR_MCP_TOKEN")
    if token:
        headers["Authorization"]="Bearer "+token

    def get(name,**args):
        nonlocal rid
        require(name in ("get_app_state","get_timelines","list_timelines","get_camera_framing"),
                "unsupported read-only native request")
        require(name!="get_camera_framing" or "fit_fraction" not in args,"unsupported framing operation")
        rid+=1
        request=json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
                            "params":{"name":name,"arguments":args}},allow_nan=False).encode()
        conn=http.client.HTTPConnection("127.0.0.1",port,timeout=180)
        try:
            conn.request("POST","/mcp",request,headers)
            response=conn.getresponse()
            require(response.status==200,f"native editor returned http {response.status}")
            data=response.read(MAX_REPLY+1)
            require(len(data)<=MAX_REPLY,"native response too large")
        finally:
            conn.close()
        reply=json.loads(data)
        require(reply.get("id")==rid and reply.get("jsonrpc")=="2.0" and "error" not in reply,
                "invalid native response")
        result=reply["result"]
        content=result["content"]
        require(len(content)==1 and content[0]["type"]=="text","invalid native text response")
        require(not result.get("isError"),f"{name}: {content[0].get('text','native request failed')}")
        answer=json.loads(content[0]["text"])
        require(isinstance(answer,dict),"invalid native metadata")
        return answer
    return get


def basis(position,target):
    forward=unit(sub(target,position))
    right=unit(cross([0,0,1],forward))
    up=unit(cross(forward,right))
    return forward,right,up


def project(p,position,axes,tx,ty):
    forward,right,up=axes
    delta=sub(p,position)
    depth=dot(delta,forward)
    require(depth>EPS,"marker behind proposed camera")
    return {"uv":[.5+dot(delta,right)/(2*depth*tx),.5-dot(delta,up)/(2*depth*ty)],
            "optical_depth":depth}


def shot(label,anchor,back,anchor_uv,markers,points,fov,fraction,width,height,near,far):
    fov=canonical(fov)
    tx=math.tan(math.radians(fov)/2)*width/height
    ty=math.tan(math.radians(fov)/2)
    axes=basis(back,[0,0,0])
    forward,right,up=axes
    lo=(1-fraction)/2+.005
    hi=1-lo
    u,v=anchor_uv
    require(lo<u<hi and lo<v<hi,"requested anchor lies outside safe fit rectangle")
    least=max(near+.02,.1)
    most=far-.02
    for sid in markers:
        delta=sub(points[sid],anchor)
        z=dot(delta,forward)
        least=max(least,near+.02-z)
        most=min(most,far-.02-z)
        for coordinate,desired in ((dot(delta,right)/(2*tx),u),(-dot(delta,up)/(2*ty),v)):
            least=max(least,(coordinate-(hi-.5)*z)/(hi-desired),
                      ((lo-.5)*z-coordinate)/(desired-lo))
    distance=math.ceil(least*1e5)/1e5+.001
    require(distance<most and distance<1e5,f"{label}: no camera distance satisfies fit and native clip range")
    aim=add(anchor,add(mul(right,-(u-.5)*2*distance*tx),mul(up,(v-.5)*2*distance*ty)))
    position=[canonical(x) for x in add(aim,mul(back,distance))]
    target=[canonical(x) for x in aim]
    axes=basis(position,target)
    projected=[]
    for sid in markers:
        item=project(points[sid],position,axes,tx,ty)
        require(near<item["optical_depth"]<far and all((1-fraction)/2<=x<=(1+fraction)/2 for x in item["uv"]),
                f"{label}: canonical camera does not fit marker {sid}")
        projected.append({"save_id":sid,**item})
    actual_anchor=project(anchor,position,axes,tx,ty)["uv"]
    require(math.dist(actual_anchor,anchor_uv)<1e-4,f"{label}: canonical anchor projection changed")
    return {"shot":label,"position":position,"target":target,"vertical_fov":fov,"fit_fraction":fraction,
            "anchor_uv":actual_anchor,"markers":projected}


def coverage(args):
    require(1<=args.port<=65535 and 0<=args.frame<=1000000,"invalid loopback port or frame")
    require(64<=args.width<=1280 and 64<=args.height<=1280,"invalid review dimensions")
    require(all(math.isfinite(x) for x in (args.wide_fov,args.single_fov,args.fit_fraction,
            args.look_room,args.eye_y,args.single_angle)) and 10<=args.wide_fov<=100 and
            10<=args.single_fov<=100 and .55<=args.fit_fraction<=.9 and
            .05<=args.look_room<=.2 and .25<=args.eye_y<=.45 and 35<=args.single_angle<=75,
            "invalid bounded coverage framing options")
    explicit=[args.a_axis,args.b_axis,args.a_eye,args.b_eye,args.a_forward,args.b_forward]
    groups=[args.a_wide_marker,args.b_wide_marker,args.a_single_marker,args.b_single_marker]
    require(len(set(explicit))==6 and all(3<=len(g)<=10 and len(set(g))==len(g) for g in groups),
            "choose distinct line, eye and facing ids, and 3 to 10 distinct markers per actor per shot size")
    a_markers=set([args.a_axis,args.a_eye,args.a_forward]+groups[0]+groups[2])
    b_markers=set([args.b_axis,args.b_eye,args.b_forward]+groups[1]+groups[3])
    require(not a_markers&b_markers,"marker ids must belong to one actor only")
    ids=list(dict.fromkeys(explicit+[sid for group in groups for sid in group]))
    require(len(ids)<=31 and args.reference_camera not in ids and
            all(0<len(sid)<=256 and sid.strip()==sid for sid in [args.reference_camera,*ids]),
            "choose at most 31 explicit spatial ids and a separate existing reference camera")
    get=native_get(args.port)

    def snapshot():
        app=get("get_app_state")
        require(app["assets_ready"] and not app["timeline_playing"] and not app["window_state"] and
                not app["placing"] and app["timeline_marker"]==args.frame and app.get("project_file") and
                app["world_axes"]=="+X right, +Y forward, +Z up" and
                app.get("export",{}).get("state") not in ("starting","running"),
                "open a saved idle project at the explicit integer marker")
        details=get("get_timelines",save_ids=ids,include_keyframes=False,include_children=False)
        require([r["save_id"] for r in details["timelines"]]==ids,"unexpected native spatial identities")
        require(all(not r["hide"] for r in details["timelines"]),"hidden subject marker")
        framing=get("get_camera_framing",camera_save_id=args.reference_camera,target_save_ids=ids,
                    width=args.width,height=args.height)
        require(framing["camera_save_id"]==args.reference_camera and framing["frame"]==args.frame and
                framing["width"]==args.width and framing["height"]==args.height and
                framing["projection"]=="unshaken_perspective" and
                [r["save_id"] for r in framing["targets"]]==ids,"unexpected native perspective metadata")
        return {"app":app,"timelines":get("list_timelines"),"markers":details["timelines"],"reference_framing":framing}

    before=snapshot()
    points={row["save_id"]:vec(row["world_pos"]) for row in before["markers"]}
    framing=before["reference_framing"]
    near,far=framing["near_clip"],framing["far_clip"]
    require(all(math.isfinite(x) for x in (near,far)) and 0<near<far,"invalid native clip range")
    a,b=points[args.a_axis],points[args.b_axis]
    delta=horizontal(sub(b,a))
    require(math.sqrt(dot(delta,delta))>=1,"actors need distinct XY line-of-action markers")
    axis=unit(delta)
    side=mul([-axis[1],axis[0],0],1 if args.side=="positive" else -1)
    eyes=[args.a_eye,args.b_eye]
    faces=[args.a_forward,args.b_forward]
    directions=[unit(horizontal(sub(points[face],points[eye]))) for eye,face in zip(eyes,faces)]
    require(dot(directions[0],axis)>.7 and dot(directions[1],mul(axis,-1))>.7,
            "dialogue facing proxies do not point inward along the line of action")
    wide=list(dict.fromkeys([*groups[0],*groups[1],*eyes]))
    close=[list(dict.fromkeys([*groups[2],eyes[0]])),list(dict.fromkeys([*groups[3],eyes[1]]))]
    require(all(any(math.dist(points[g[0]],points[sid])>EPS for sid in g[1:]) for g in groups),
            "degenerate framing markers")
    center=[(min(points[sid][i] for sid in wide)+max(points[sid][i] for sid in wide))/2 for i in range(3)]
    master=shot("master",center,side,[.5,.5],wide,points,args.wide_fov,args.fit_fraction,args.width,args.height,near,far)
    t=math.radians(args.single_angle)
    shots=[master]
    for i in range(2):
        toward=mul(axis,1 if i==0 else -1)
        back=unit(add(mul(toward,math.cos(t)),mul(side,math.sin(t))))
        right=basis(back,[0,0,0])[1]
        partner_right=dot(toward,right)>0
        eye_u=.5-args.look_room if partner_right else .5+args.look_room
        row=shot("single-a" if i==0 else "single-b",points[eyes[i]],back,[eye_u,args.eye_y],
                 close[i],points,args.single_fov,args.fit_fraction,args.width,args.height,near,far)
        view=unit(horizontal(sub(row["position"],points[eyes[i]])))
        require(dot(view,directions[i])>.2,f"{row['shot']}: proposed camera not on presented face side")
        row["eye_save_id"]=eyes[i]
        row["partner_screen_side"]="right" if partner_right else "left"
        shots.append(row)

    wide_eyes={p["save_id"]:p["uv"] for p in master["markers"] if p["save_id"] in eyes}
    require(abs(wide_eyes[eyes[0]][0]-wide_eyes[eyes[1]][0])>=.08,"master does not separate eye markers on screen")
    master["eye_screen_order"]=sorted(eyes,key=lambda sid:wide_eyes[sid][0])
    mid=mul(add(a,b),.5)
    for row in shots:
        offset=sub(row["position"],a)
        sign=delta[0]*offset[1]-delta[1]*offset[0]
        require((sign>EPS if args.side=="positive" else sign<-EPS),"proposed camera crosses requested line side")
        row["native_side_prediction"]=sign
    continuity=[]
    for i,j in ((0,1),(0,2),(1,2)):
        d1=unit(horizontal(sub(shots[i]["position"],mid)))
        d2=unit(horizontal(sub(shots[j]["position"],mid)))
        continuity.append({"a":shots[i]["shot"],"b":shots[j]["shot"],"crossed_180_axis":False,
                           "camera_angle_change_deg":math.degrees(math.acos(max(-1,min(1,dot(d1,d2)))))})
    require(snapshot()==before,"native project changed during read-only planning; discard plan")
    fingerprint=hashlib.sha256(json.dumps(before,sort_keys=True,separators=(",",":"),allow_nan=False).encode()).hexdigest()
    return {"version":1,"kind":"dialogue_coverage","read_only":True,"project_file":before["app"]["project_file"],
            "scene_fingerprint":fingerprint,"frame":args.frame,"width":args.width,"height":args.height,
            "side":args.side,"line_save_ids":[args.a_axis,args.b_axis],"eye_save_ids":eyes,
            "native_clip":{"near":near,"far":far},"projection":"unshaken_perspective",
            "shots":shots,"continuity":continuity,
            "limits":"proposed static horizontal perspective angles and explicit marker framing; not mesh bounds, visibility, collision, optical effects, eye contact, authored cuts or aesthetic quality. Review actual images from a disposable copy."}


def main():
    parser=argparse.ArgumentParser(description="plan an explicit same-side dialogue master and singles without editing the project")
    parser.add_argument("--port",required=True,type=int)
    parser.add_argument("--output",required=True,type=Path)
    parser.add_argument("--reference-camera",required=True)
    for role in ("a","b"):
        for field in ("axis","eye","forward"):
            parser.add_argument(f"--{role}-{field}",required=True)
        for field in ("wide-marker","single-marker"):
            parser.add_argument(f"--{role}-{field}",required=True,action="append")
    parser.add_argument("--frame",required=True,type=int)
    parser.add_argument("--side",required=True,choices=("positive","negative"))
    parser.add_argument("--width",type=int,default=384)
    parser.add_argument("--height",type=int,default=216)
    parser.add_argument("--wide-fov",type=float,default=42)
    parser.add_argument("--single-fov",type=float,default=32)
    parser.add_argument("--fit-fraction",type=float,default=.8)
    parser.add_argument("--look-room",type=float,default=.12)
    parser.add_argument("--eye-y",type=float,default=.36)
    parser.add_argument("--single-angle",type=float,default=55)
    args=parser.parse_args()
    try:
        require(args.output.parent.is_dir() and not os.path.lexists(args.output),"choose a fresh output file under an existing parent")
        result=coverage(args)
        data=json.dumps(result,indent=2,allow_nan=False)+"\n"
        with args.output.open("x",encoding="utf-8") as stream:
            stream.write(data)
    except (ValueError,KeyError,TypeError,OSError,http.client.HTTPException) as error:
        print(error,file=sys.stderr)
        return 1
    return 0


if __name__=="__main__":
    raise SystemExit(main())
