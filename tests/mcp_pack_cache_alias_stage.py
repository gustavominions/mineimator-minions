import argparse
import json
import shutil
import struct
import tempfile
import time
import urllib.request
import zipfile
import zlib
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--disposable-editor", type=int, required=True)
parser.add_argument("--root", type=Path, required=True)
opt = parser.parse_args()
root = opt.root.resolve()
url = f"http://127.0.0.1:{opt.disposable_editor}/mcp"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid = 0

def call(name, /, **args):
    global rid
    rid += 1
    body = {"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":name,"arguments":args}}
    req = urllib.request.Request(url, json.dumps(body).encode(),
        headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req, timeout=120) as res:
        reply = json.load(res)
    assert reply["id"] == rid and "error" not in reply, reply
    result = reply["result"]
    assert not result.get("isError"), (name,args,result)
    return json.loads(result["content"][0]["text"])

def wait_json(path, limit=600):
    deadline = time.monotonic() + limit
    while time.monotonic() < deadline:
        if path.exists():
            try:
                return json.loads(path.read_text(encoding="utf8"))
            except json.JSONDecodeError:
                pass
        time.sleep(.2)
    raise AssertionError(("native pack alias output timed out",str(path)))

def manifest(label, min_mtime=0):
    path = root / (label + ".json")
    deadline = time.monotonic() + 1200
    while time.monotonic() < deadline:
        assert not (root/(label+".failed")).exists(), ("native worker failed",label)
        if path.exists() and path.stat().st_mtime_ns > min_mtime:
            state = wait_json(path, 5)
            assert state["label"] == label and len(state["phases"]) == 4, state
            assert state["bytes"] > 0 and Path(state["baseline"]).stat().st_size == state["bytes"],state
            assert Path(state["candidate"]).stat().st_size == state["bytes"],state
            if label == "alias-rich":
                assert state["aliases"] >= 60, ("actual named rich pack did not alias",state)
            return state, path.stat().st_mtime_ns
        time.sleep(.2)
    raise AssertionError(("native pack alias worker timed out",label))

def probe(label, phase, sample=""):
    prefix = label+"-"+phase
    req = root/(prefix+".request")
    report = root/(prefix+".probe.json")
    files = [root/(prefix+"-armor.png")] + ([root/(prefix+"-sample.png")] if sample else [])
    for p in [req,report]+files:
        if p.exists():
            p.unlink()
    req.write_text(json.dumps({"sample":sample}),encoding="utf8")
    state = wait_json(report, 90)
    assert state["label"] == label and state["phase"] == phase and state["names"],state
    pngs = [p.read_bytes() for p in files]
    assert all(x.startswith(b"\x89PNG\r\n\x1a\n") for x in pngs),prefix
    print("native pack alias probe",prefix,"cache",state["cache"],"textures",len(state["textures"]),flush=True)
    return state,pngs

def same(a,b):
    sa,pa = a
    sb,pb = b
    for key in ("label","format","textures","names","sample_size","armor_size"):
        assert sa.get(key)==sb.get(key),(key,sa.get("phase"),sb.get("phase"))
    assert pa==pb,("actual rendered sample/armor bytes changed",sa["phase"],sb["phase"])

def png(width,height,rows):
    def chunk(name,data):
        return struct.pack(">I",len(data))+name+data+struct.pack(">I",zlib.crc32(name+data))
    raw = b"".join(b"\0"+bytes(v for color in row for v in color) for row in rows)
    return b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",width,height,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(raw))+chunk(b"IEND",b"")

def large(seed):
    size=256
    return png(size,size,[[( (x*17+y*29+seed)&255,(x*7+y*13+seed*3)&255,
        (x*41+y*5+seed*11)&255,255 if (x+y)%17 else 160) for x in range(size)] for y in range(size)])

def make_pack(path,label,names):
    base=tuple((20+i*27,20+i*27,20+i*27,255) for i in range(8))
    gold=tuple((20+i*25,230-i*19,51+i*20,255) for i in range(8))
    prefix="assets/minecraft/textures/"
    with zipfile.ZipFile(path,"w",compression=zipfile.ZIP_DEFLATED) as z:
        z.writestr("pack.mcmeta",json.dumps({"pack":{"description":"native authored cache alias QA","min_format":[97,1],"max_format":[97,1]}}))
        z.writestr(prefix+"block/stone.png",png(16,16,[[(90,100,110,255)]*16 for _ in range(16)]))
        z.writestr(prefix+"trims/entity/humanoid/sentry.png",png(64,32,[[base[(x//8)%8] for x in range(64)] for _ in range(32)]))
        z.writestr(prefix+"palettes/trim_base.png",png(8,1,[base]))
        z.writestr(prefix+"palettes/trim/gold.png",png(8,1,[gold]))
        if label=="alias-sparse":
            z.writestr(prefix+names[0]+".png",large(23))
        else:
            rich=label=="alias-rich"
            common=[large(51),large(67),large(91)] if rich else None
            for n,name in enumerate(names):
                for channel,suffix in enumerate(("", "_s", "_n")):
                    data=common[channel] if rich else large(n*3+channel+101)
                    z.writestr(prefix+name+suffix+".png",data)

def wait_ready(filename):
    deadline=time.monotonic()+180
    while time.monotonic()<deadline:
        app=call("get_app_state")
        rows=call("list_resources")["resources"]
        match=[x for x in rows if Path(x["filename"]).name==filename]
        if app["assets_ready"] and not app["window_state"] and len(match)==1 and match[0]["ready"]:
            return
        time.sleep(.2)
    raise AssertionError(("native alias pack did not load",filename,rows,app))

def actual_cache_copy(state,kind):
    source=Path(state[kind])
    actual=Path(state["actual"])
    assert actual.name.endswith(".packcache") and source.is_file(),state
    assert source.resolve()!=actual.resolve(),state
    shutil.copyfile(source,actual)
    assert actual.stat().st_size==state["bytes"],state

assert call("get_app_state")["assets_ready"]
base=probe("base","cold")
base_manifest,_=manifest("base")
assert base[0]["cache"] is False, "native base pack was not cold"
names=[n for n in base[0]["names"] if n.startswith("entity/") and not any(s in n for s in
    ("steve","alex","player","armor","trims","palettes","..")) and "/" in n and not n.endswith(("_s","_n"))]
names=list(dict.fromkeys(names))[:64]
assert len(names)>=24,("native real model texture inventory insufficient",names)
sample=names[0]
with tempfile.TemporaryDirectory(prefix="native-pack-alias-") as work:
    folder=Path(work)
    samples={}
    for label in ("alias-sparse","alias-rich","alias-unique"):
        source=folder/(label+".zip")
        make_pack(source,label,names)
        original=source.read_bytes()
        call("project_action",action="new",name=label,folder=str(folder/(label+"-project")))
        imported=call("import_asset",path=str(source),type="pack")
        assert imported["save_id"],imported
        wait_ready(source.name)
        saved=Path(call("project_action",action="save")["path"])
        cold=probe(label,"cold",sample)
        assert cold[0]["cache"] is False,cold[0]["cache"]
        state,mtime=manifest(label)
        for attempt in range(3):
            assert call("project_action",action="open",path=str(saved))["loaded"]
            wait_ready(source.name)
            warm=probe(label,"reopen",sample)
            same(cold,warm)
            if warm[0]["cache"]:
                break
            state,mtime=manifest(label,mtime)
        else:
            raise AssertionError(("native stable alias cache did not load",label))
        for kind in ("baseline","candidate"):
            phase="legacy" if kind=="baseline" else "candidate"
            actual_cache_copy(state,kind)
            assert call("project_action",action="open",path=str(saved))["loaded"]
            wait_ready(source.name)
            loaded=probe(label,phase,sample)
            assert loaded[0]["cache"],(label,phase,"cache file rejected")
            same(cold,loaded)
        assert source.read_bytes()==original,("native source pack changed",label)
        samples[label]=cold[1][1]
    assert samples["alias-sparse"]!=samples["alias-rich"],"native authored entity sample positive control failed"
    assert samples["alias-rich"]!=samples["alias-unique"],"native distinct authored entity sample positive control failed"
print("native pack cache exact bytes real texture render and legacy candidate reopen passed",flush=True)
