import gzip
import struct
import sys
import zlib
from pathlib import Path

p = Path(sys.argv[1])
p.mkdir(parents=True, exist_ok=True)
pack = struct.pack

def string(s):
    b = s.encode("utf-8")
    return pack(">H", len(b)) + b

def tag(t, name, value):
    return bytes([t]) + string(name) + value

def integer(name, value):
    return tag(3, name, pack(">i", value))

def long(name, value):
    return tag(4, name, pack(">q", value))

def text(name, value):
    return tag(8, name, string(value))

def compound(name, *items):
    return tag(10, name, b"".join(items) + b"\0")

def sequence(name, t, values):
    return tag(9, name, bytes([t]) + pack(">i", len(values)) + b"".join(values))

def make_region(folder, block, varying=False):
    folder.mkdir(parents=True, exist_ok=True)
    sky, blocklight = bytearray(), bytearray()
    for i in range(2048):
        x = (i * 2) % 16
        sky.append((2 + x // 2) | ((2 + (x + 1) // 2) << 4))
        blocklight.append((1 + x // 4) | ((1 + (x + 1) // 4) << 4))
    locations = bytearray(4096)
    body = bytearray()
    materials = [block, "minecraft:air"] + ["minecraft:lava"] * 4 if varying else [block]
    for x, material in enumerate(materials):
        lava = x >= 2
        unlit = 2 <= x <= 3
        palette = [text("Name", material) + (compound("Properties", text("level", "0")) if lava else b"") + b"\0"]
        packed = b""
        if x in (3, 5):
            palette.append(text("Name", "minecraft:stone") + b"\0")
            words = [0] * 255 + [1 << 60]
            packed = tag(12, "data", pack(">i", len(words)) + b"".join(pack(">q", word) for word in words))
        light = b""
        if lava and not unlit:
            stored = bytes([255]) * 2048 if x == 4 else bytes([255]) * 2047 + bytes([15])
            light = tag(7, "BlockLight", pack(">i", 2048) + stored)
        elif not unlit:
            light = (tag(7, "SkyLight", pack(">i", 2048) + (bytes(sky) if varying else bytes([255]) * 2048))
                     + tag(7, "BlockLight", pack(">i", 2048) + (bytes(blocklight) if varying else bytes(2048))))
        section = (tag(1, "Y", bytes([4]))
                   + compound("block_states", sequence("palette", 10, palette), packed)
                   + compound("biomes", sequence("palette", 8, [string("minecraft:plains")]))
                   + light + b"\0")
        chunk = compound("", integer("DataVersion", 2975), integer("xPos", x),
                         integer("yPos", -4), integer("zPos", 0), text("Status", "full"),
                         long("LastUpdate", 0), long("InhabitedTime", 0),
                         tag(1, "isLightOn", b"\0" if unlit else b"\x01"),
                         sequence("sections", 10, [section]),
                         sequence("block_entities", 10, []),
                         sequence("block_ticks", 10, []),
                         sequence("fluid_ticks", 10, []),
                         sequence("PostProcessing", 9, [bytes([2]) + pack(">i", 0)] * 24),
                         compound("Heightmaps"),
                         compound("structures", compound("starts"), compound("References")))
        data = bytes([2]) + zlib.compress(chunk)
        record = pack(">I", len(data)) + data
        sectors = (len(record) + 4095) // 4096
        sector = 2 + len(body) // 4096
        locations[x * 4:x * 4 + 4] = pack(">I", (sector << 8) | sectors)
        body.extend(record.ljust(sectors * 4096, b"\0"))
    (folder / "r.0.0.mca").write_bytes(bytes(locations) + bytes(4096) + body)

level = compound("", compound("Data", text("LevelName", "fixture world"),
                              integer("version", 19133), integer("DataVersion", 2975),
                              integer("SpawnX", 8), integer("SpawnY", 64), integer("SpawnZ", 8)))
(p / "level.dat").write_bytes(gzip.compress(level, mtime=0))
make_region(p / "region", "minecraft:stone", True)
make_region(p / "DIM-1" / "region", "minecraft:netherrack")
