import argparse
import zlib
import zipfile
import hashlib
import json
import struct
import tempfile
import time
import urllib.request
from pathlib import Path

parser=argparse.ArgumentParser()
parser.add_argument("--disposable-editor", required=True, type=int)
parser.add_argument("--trim-output", type=Path)
opts=parser.parse_args()
url=f"http://127.0.0.1:{opts.disposable_editor}/mcp"
opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
rid=0

def call(name, /, **args):
    global rid
    rid+=1
    req=urllib.request.Request(url,json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call",
          "params":{"name":name,"arguments":args}}).encode(),
          headers={"Content-Type":"application/json","Accept":"application/json"})
    with opener.open(req,timeout=120) as response:
        reply=json.load(response)
    assert reply["id"]==rid and "error" not in reply,reply
    result=reply["result"]
    assert not result.get("isError"),(name,args,result)
    return json.loads(result["content"][0]["text"])


base=tuple((20+i*27,20+i*27,20+i*27,255) for i in range(8))
gold=tuple((20+i*25,230-i*19,51+i*20,255) for i in range(8))
conflict=tuple((240-i*25,20+i*15,210-i*19,255) for i in range(8))
other_base=tuple((15+i*28,15+i*28,15+i*28,255) for i in range(8))


def argb(pixel):
    r,g,b,a=pixel
    return (a<<24)|(r<<16)|(g<<8)|b


def png(width,height,rows):
    def chunk(name,data):
        return struct.pack(">I",len(data))+name+data+struct.pack(">I",zlib.crc32(name+data))
    raw=b"".join(b"\0"+bytes(channel for pixel in row for channel in pixel) for row in rows)
    return b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",width,height,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(raw))+chunk(b"IEND",b"")


def make_pack(path,case):
    # Same authored grayscale trim texture in every valid pack, no external asset.
    pattern=png(64,32,[[base[(x//8)%8] for x in range(64)] for y in range(32)])
    albedo=png(16,16,[[(90,100,110,255)]*16 for i in range(16)])
    legacy=case in ("legacy","both")
    metadata={"description":"Original trim palette QA"}
    if legacy:
        metadata["pack_format"]=46
    else:
        metadata.update({"min_format":[97,1],"max_format":[97,1]})
    assets="assets/minecraft/textures/"
    with zipfile.ZipFile(path,"w",compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("pack.mcmeta",json.dumps({"pack":metadata}))
        archive.writestr(assets+"block/stone.png",albedo)
        archive.writestr(assets+"trims/entity/humanoid/sentry.png",pattern)
        if case in ("legacy","both"):
            archive.writestr(assets+"trims/color_palettes/trim_palette.png",png(8,1,[base if case=="legacy" else other_base]))
            archive.writestr(assets+"trims/color_palettes/gold.png",png(8,1,[gold if case=="legacy" else conflict]))
        if case in ("modern","both"):
            archive.writestr(assets+"palettes/trim_base.png",png(8,1,[base]))
            archive.writestr(assets+"palettes/trim/gold.png",png(8,1,[gold]))


def wait_ready(filename):
    deadline=time.monotonic()+90
    while time.monotonic()<deadline:
        app=call("get_app_state")
        resources=call("list_resources")["resources"]
        matches=[r for r in resources if Path(r["filename"]).name==filename]
        if app["assets_ready"] and not app["window_state"] and len(matches)==1 and matches[0]["ready"]:
            return
        time.sleep(.2)
    raise AssertionError(("native trim pack readiness timed out",filename,resources,app))


def probe(case,phase):
    label=case+"-"+phase
    request=opts.trim_output/(label+".request")
    report=opts.trim_output/(label+".json")
    assert not request.exists() and not report.exists(),label
    request.write_text("probe\n",encoding="utf-8")
    deadline=time.monotonic()+30
    while time.monotonic()<deadline:
        if report.exists():
            try:
                state=json.loads(report.read_text())
                break
            except json.JSONDecodeError:
                pass
        time.sleep(.1)
    else:
        raise AssertionError(("native trim palette output missing",label))
    assert state["pack"]==case+".zip",state
    assert state["format"]==(46 if case in ("legacy","both") else 97),state
    assert len(state["base"])==len(state["gold"])==8,state
    assert all(v>0 for v in state["armor_size"]),state
    images={suffix:(opts.trim_output/(label+"-"+suffix+".png")).read_bytes()
            for suffix in ("base","gold","armor")}
    assert all(v.startswith(b"\x89PNG\r\n\x1a\n") for v in images.values())
    print("native trim palette report",label,json.dumps(state),flush=True)
    return state,images


def wait_cache_identity(report,source):
    cache=Path(report["cache_path"])
    assert cache.name==source.name+".packcache" and cache.parent.name=="packcache",(cache,source)
    expected_size=source.stat().st_size
    expected_mtime=source.stat().st_mtime_ns//1000000
    expected_version=report["assets_version"].encode("utf-8")
    expected_hash=bytes.fromhex(report["midata_sha256"])
    deadline=time.monotonic()+30
    last=None
    while time.monotonic()<deadline:
        try:
            with cache.open("rb") as stream:
                header=stream.read(128)
            fmt,version_len=struct.unpack_from(">BH",header)
            assert 0<fmt and 0<version_len<=64
            end=3+version_len
            version=header[3:end]
            hash_len=header[end]
            assert hash_len==32
            start=end+1
            midata_hash=header[start:start+hash_len]
            size,mtime=struct.unpack_from(">qq",header,start+hash_len)
            last=(fmt,version.hex(),midata_hash.hex(),size,mtime)
            if (version==expected_version and midata_hash==expected_hash and
                    size==expected_size and mtime==expected_mtime):
                print("NATIVE_TRIM_CACHE_IDENTITY",json.dumps({"file":cache.name,"format":fmt,
                    "size":size,"mtime_ms":mtime,"assets":report["assets_version"]}),flush=True)
                return
        except (OSError,ValueError,IndexError,struct.error,AssertionError):
            pass
        time.sleep(.1)
    raise AssertionError(("native trim cache writer did not publish matching source identity",source.name,last,
                          expected_size,expected_mtime))

def exercise(directory,case):
    source=directory/(case+".zip")
    make_pack(source,case)
    original=source.read_bytes()
    call("project_action",action="new",name=case,folder=str(directory/(case+"-project")))
    imported=call("import_asset",path=str(source),type="pack")
    assert imported["save_id"],imported
    wait_ready(source.name)
    saved=Path(call("project_action",action="save")["path"])
    cold,cold_images=probe(case,"cold")
    assert cold["cache"] is False,cold
    assert call("project_action",action="open",path=str(saved))["loaded"]
    wait_ready(source.name)
    warm,warm_images=probe(case,"reopen")
    assert {k:v for k,v in cold.items() if k!="cache"}=={k:v for k,v in warm.items() if k!="cache"},(cold,warm)
    assert warm_images==cold_images,(case,"first reopen texture mismatch")
    # First save may update local source mtime; a second reopen must hit the stable cache.
    if not warm["cache"]:
        local=saved.parent/source.name
        assert local.read_bytes()==original
        wait_cache_identity(warm,local)
        assert call("project_action",action="open",path=str(saved))["loaded"]
        wait_ready(source.name)
        warm,warm_images=probe(case,"warm")
    assert warm["cache"] is True,(case,"stable cache was not loaded",warm)
    assert {k:v for k,v in cold.items() if k!="cache"}=={k:v for k,v in warm.items() if k!="cache"},(cold,warm)
    assert warm_images==cold_images,(case,"warm texture mismatch")
    assert source.read_bytes()==original
    return cold,cold_images


assert call("get_app_state")["assets_ready"] and opts.trim_output
with tempfile.TemporaryDirectory(prefix="minions-trim-palette-") as tmp:
    directory=Path(tmp)
    results={case:exercise(directory,case) for case in ("control","legacy","modern","both")}
    control,control_images=results["control"]
    old,old_images=results["legacy"]
    new,new_images=results["modern"]
    both,both_images=results["both"]
    review={case:{"state":state,"png":{k:hashlib.sha256(v).hexdigest() for k,v in images.items()}}
            for case,(state,images) in results.items()}
    print("native relocated trim palettes review",json.dumps(review),flush=True)
    (opts.trim_output/"review.json").write_text(json.dumps(review,indent=2),encoding="utf-8")
    expected_base=[argb(v) for v in base]
    expected_gold=[argb(v) for v in gold]
    assert new["base"]==expected_base and new["gold"]==expected_gold,review
    assert control["base"]!=expected_base and control["gold"]!=expected_gold,review
    assert new_images["armor"]!=control_images["armor"],("custom native trim palette must visibly change armor composite",review)
    assert both["base"]==expected_base and both["gold"]==expected_gold,review
    assert both_images==new_images,review
    assert old["base"]==expected_base and old["gold"]==expected_gold,review
    assert old_images==new_images,review
print("native legacy trim palette relocation preserves exact model textures and rendered armor composite",flush=True)
