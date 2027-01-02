import base64
import gzip
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

from mcp_world_export import array, be, compound, container, nlist, number, root, tag, text

out = Path(sys.argv[1]).resolve()
assert out.is_dir()

def png_chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)

pixels = b"".join(b"\0" + b"".join(bytes((220 if x < 32 else 20, 40 if y < 32 else 210,
                                          180 if (x // 8 + y // 8) % 2 else 30, 255))
                                       for x in range(64)) for y in range(64))
png = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 64, 8, 6, 0, 0, 0))
png += png_chunk(b"IDAT", zlib.compress(pixels)) + png_chunk(b"IEND", b"")
digest = hashlib.sha256(png).hexdigest()
(out / "skin.png").write_bytes(png)
payload = base64.b64encode(json.dumps({"textures":{"SKIN":{"url":"https://textures.minecraft.net/texture/" + digest}}},
                                      separators=(",",":")).encode()).decode()
metadata = base64.b64encode(b"owned fixture property").decode()
for mode in ("legacy","ordered","reordered"):
    properties = [compound(text("name","textures"),text("value",payload))]
    if mode=="reordered":
        properties.insert(0,compound(text("name","fixture"),text("value",metadata)))
    if mode=="legacy":
        owner=container("SkullOwner",text("Name","QAHead"),container("Properties",
                        nlist("textures",10,[compound(text("Value",payload))])))
    else:
        owner=container("profile",text("name","QAHead"),nlist("properties",10,properties))
    entity=compound(text("Id","minecraft:skull"),tag(11,"Pos",be("iiii",3,0,0,0)),container("Data",owner))
    schematic=container("Schematic",number("Version",3),number("DataVersion",3700 if mode=="legacy" else 5009),
                        number("Width",1,2),number("Height",1,2),number("Length",1,2),
                        tag(11,"Offset",be("iiii",3,0,0,0)),
                        container("Blocks",container("Palette",number("minecraft:air",0),number("minecraft:player_head[rotation=0]",1)),
                                  array("Data",bytes([1])),nlist("BlockEntities",10,[entity])),
                        nlist("Entities",10))
    data=gzip.compress(root(schematic),mtime=0)
    assert len(data)<50*1024
    (out/(mode+".schem")).write_bytes(data)
