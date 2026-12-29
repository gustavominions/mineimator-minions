import argparse
import gzip
import hashlib
import json
from pathlib import Path
import struct
import zlib

def put(fmt, *args):
    return struct.pack(">" + fmt, *args)

def string(value):
    raw = value.encode("utf-8")
    return put("H", len(raw)) + raw

def tag(kind, name, value):
    return bytes([kind]) + string(name) + value

def compound(*tags):
    return b"".join(tags) + b"\0"

def named_compound(name, *tags):
    return tag(10, name, compound(*tags))

def integer(name, value):
    return tag(3, name, put("i", value))

def text(name, value):
    return tag(8, name, string(value))

def seq(name, kind, entries):
    return tag(9, name, bytes([kind]) + put("i", len(entries)) + b"".join(entries))

def byte_array(name, values):
    return tag(7, name, put("i", len(values)) + values)

def section(y, ids, indices=None, sky=None, blocklight=None):
    def state(name):
        properties = {"minecraft:grass_block": ("snowy", "false"), "minecraft:water": ("level", "0")}.get(name)
        return compound(text("Name", name), named_compound("Properties", text(*properties)) if properties else b"")
    palette = [state(name) for name in ids]
    state_data = b""
    if indices is not None:
        assert len(indices) == 4096
        bits = max(4, (len(ids) - 1).bit_length())
        per_word = 64 // bits
        longs = []
        for offset in range(0, len(indices), per_word):
            word = 0
            for j, index in enumerate(indices[offset:offset + per_word]):
                assert 0 <= index < len(ids)
                word |= index << (j * bits)
            longs.append(put("Q", word))
        state_data = tag(12, "data", put("i", len(longs)) + b"".join(longs))
    lights = b""
    if sky is not None:
        lights += byte_array("SkyLight", sky)
    if blocklight is not None:
        lights += byte_array("BlockLight", blocklight)
    return compound(tag(1, "Y", put("b", y)),
                    named_compound("block_states", seq("palette", 10, palette), state_data),
                    named_compound("biomes", seq("palette", 8, [string("minecraft:plains")])),
                    lights)

def build_chunk(cx, cz):
    full = [section(y, ["minecraft:stone"], None, bytes(2048), bytes(2048)) for y in (0,1,2)]
    ids = ["minecraft:stone", "minecraft:dirt", "minecraft:grass_block", "minecraft:air", "minecraft:sand", "minecraft:water"]
    # undulating natural-ish heights and shoreline in a normal paletted section
    values = []
    skylight = []
    for y in range(16):
        for z in range(16):
            for x in range(16):
                wx, wz = cx*16+x, cz*16+z
                height = 5 + ((wx // 7 + wz // 11 + (wx*wz)//137) % 7)
                shore = ((wx // 13 + wz // 9) % 5 == 0)
                if y < height - 2:
                    value = 0
                elif y < height:
                    value = 1 if not shore else 4
                elif y == height:
                    value = 2 if not shore else 4
                elif shore and y <= 8:
                    value = 5
                else:
                    value = 3
                values.append(value)
                skylight.append(15 if value in (3,5) else 0)
    sky=bytes(skylight[i] | skylight[i+1]<<4 for i in range(0,4096,2))
    full.append(section(3, ids, values, sky, bytes(2048)))
    full.append(section(4, ["minecraft:air"], None, bytes([255])*2048, bytes(2048)))
    return tag(10, "", compound(integer("DataVersion", 3700), integer("xPos",cx),integer("zPos",cz),
                                  integer("yPos",-4),text("Status","minecraft:full"),
                                  tag(1,"isLightOn",b"\x01"),
                                  seq("sections",10,full),seq("block_entities",10,[]),
                                  seq("block_ticks",10,[]),seq("fluid_ticks",10,[]),
                                  named_compound("Heightmaps"),
                                  named_compound("structures",named_compound("starts"),named_compound("References"))))

def create(root, width, compression):
    region_dir = root / "region"
    region_dir.mkdir(parents=True)
    loc = bytearray(4096)
    body = bytearray()
    start = (32-width)//2
    for cz in range(start, start+width):
        for cx in range(start, start+width):
            data = build_chunk(cx,cz)
            method = 2 if compression == "zlib" else 3
            payload = zlib.compress(data,6) if method == 2 else data
            record = put("I",len(payload)+1)+bytes([method])+payload
            n = (len(record)+4095)//4096
            slot = cz*32+cx
            loc[slot*4:slot*4+4] = put("I", ((2+len(body)//4096)<<8)|n)
            body.extend(record + bytes(n*4096-len(record)))
    region = region_dir / "r.0.0.mca"
    region.write_bytes(loc + bytes(4096) + body)
    level = tag(10,"",compound(named_compound("Data",integer("version",19133),
        integer("DataVersion",3700),text("LevelName","minions preview benchmark"),integer("SpawnX",256),
        integer("SpawnY",64),integer("SpawnZ",256))))
    (root/"level.dat").write_bytes(gzip.compress(level,mtime=0))
    print(json.dumps({"region":str(region),"chunks":width*width,"sections":width*width*5,
                      "blocks":width*width*5*4096,"compression":compression,
                      "bytes":region.stat().st_size,"sha256":hashlib.sha256(region.read_bytes()).hexdigest()}))

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("--width", choices=(4,8,12), type=int, default=8)
    parser.add_argument("--compression", choices=("zlib","raw"), default="zlib")
    args=parser.parse_args()
    create(args.root,args.width,args.compression)
