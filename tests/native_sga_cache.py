import argparse
import hashlib
import json
import os
import shutil
from pathlib import Path

parser=argparse.ArgumentParser()
parser.add_argument("action",choices=("capture","restore","verify"))
parser.add_argument("--cache",required=True,type=Path)
parser.add_argument("--source",required=True,type=Path)
parser.add_argument("--evidence",required=True,type=Path)
parser.add_argument("--format",required=True,type=int)
opts=parser.parse_args()

def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream,"sha256").hexdigest()

def identity(cache,source):
    with cache.open("rb") as stream:
        version=stream.read(1)
    assert len(version)==1 and version[0]==opts.format,(cache,version,opts.format)
    return {"format":version[0],"cache_bytes":cache.stat().st_size,"cache_sha256":digest(cache),
            "source_bytes":source.stat().st_size,"source_sha256":digest(source),
            "source_mtime_ns":source.stat().st_mtime_ns}

copy=opts.evidence/"cache.packcache"
record=opts.evidence/"identity.json"
if opts.action=="capture":
    opts.evidence.mkdir(parents=True,exist_ok=True)
    assert not copy.exists() and not record.exists()
    saved=identity(opts.cache,opts.source)
    shutil.copyfile(opts.cache,copy)
    assert digest(copy)==saved["cache_sha256"]
    record.write_text(json.dumps(saved,sort_keys=True),encoding="utf-8")
else:
    saved=json.loads(record.read_text(encoding="utf-8"))
    assert saved["format"]==opts.format and digest(copy)==saved["cache_sha256"]
    assert opts.source.stat().st_size==saved["source_bytes"] and digest(opts.source)==saved["source_sha256"]
    if opts.action=="restore":
        assert not opts.cache.exists()
        opts.cache.parent.mkdir(parents=True,exist_ok=True)
        os.utime(opts.source,ns=(opts.source.stat().st_atime_ns,saved["source_mtime_ns"]))
        shutil.copyfile(copy,opts.cache)
    actual=identity(opts.cache,opts.source)
    assert actual["source_mtime_ns"]//1000000==saved["source_mtime_ns"]//1000000
    assert {k:v for k,v in actual.items() if k!="source_mtime_ns"}=={k:v for k,v in saved.items() if k!="source_mtime_ns"},(saved,actual)
print("NATIVE_DERIVED_CACHE",opts.action,json.dumps(saved,sort_keys=True),flush=True)
