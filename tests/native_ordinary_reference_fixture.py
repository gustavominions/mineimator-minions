import json
from pathlib import Path
import struct
import sys
import zipfile
import zlib

root=Path(sys.argv[1]).resolve()
assert root.is_dir()

def chunk(name,data):
    return struct.pack(">I",len(data))+name+data+struct.pack(">I",zlib.crc32(name+data)&0xffffffff)

def texture(size,blue):
    rows=b"".join(b"\0"+b"".join(bytes((x%256,y%256,blue,255)) for x in range(size)) for y in range(size))
    return b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",size,size,8,6,0,0,0))+chunk(b"IDAT",zlib.compress(rows))+chunk(b"IEND",b"")

(root/"reference-a.png").write_bytes(texture(256,31))
(root/"reference-b.png").write_bytes(texture(256,193))
with zipfile.ZipFile(root/"reference-pack.zip","w",compression=zipfile.ZIP_DEFLATED) as archive:
    archive.writestr("pack.mcmeta",json.dumps({"pack":{"pack_format":5,"description":"disposable reference fixture"}}))
    archive.writestr("assets/minecraft/textures/block/stone.png",texture(16,127))
