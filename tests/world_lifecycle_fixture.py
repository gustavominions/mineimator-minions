import gzip
import os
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

def make_region(folder, block, varying=False, data_version=2975, y_pos=-4, biome="minecraft:plains", skylight=True):
    folder.mkdir(parents=True, exist_ok=True)
    sky, blocklight = bytearray(), bytearray()
    for i in range(2048):
        x = (i * 2) % 16
        sky.append((2 + x // 2) | ((2 + (x + 1) // 2) << 4))
        blocklight.append((1 + x // 4) | ((1 + (x + 1) // 4) << 4))
    locations = bytearray(4096)
    body = bytearray()
    materials = [block, "minecraft:air"] + ["minecraft:lava"] * 4 + ["minecraft:cave_air"] * 2 if varying else [block]
    for x, material in enumerate(materials):
        lava = 2 <= x <= 5
        unlit = 2 <= x <= 3
        palette = [text("Name", material) + (compound("Properties", text("level", "0")) if lava else b"") + b"\0"]
        packed = b""
        if x in (3, 5, 7):
            palette.append(text("Name", "minecraft:void_air" if x == 7 else "minecraft:stone") + b"\0")
            words = [0] * 255 + [1 << 60]
            packed = tag(12, "data", pack(">i", len(words)) + b"".join(pack(">q", word) for word in words))
        light = b""
        if lava and not unlit:
            stored = bytes([255]) * 2048 if x == 4 else bytes([255]) * 2047 + bytes([15])
            light = tag(7, "BlockLight", pack(">i", 2048) + stored)
        elif not unlit:
            light = ((tag(7, "SkyLight", pack(">i", 2048) + (bytes(sky) if varying else bytes([255]) * 2048)) if skylight else b"")
                     + tag(7, "BlockLight", pack(">i", 2048) + (bytes(blocklight) if varying else bytes(2048))))
        section = (tag(1, "Y", bytes([4]))
                   + compound("block_states", sequence("palette", 10, palette), packed)
                   + compound("biomes", sequence("palette", 8, [string(biome)]))
                   + light + b"\0")
        chunk = compound("", integer("DataVersion", data_version), integer("xPos", x),
                         integer("yPos", y_pos), integer("zPos", 0), text("Status", "minecraft:full" if data_version >= 4554 else "full"),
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

def player_fields(x, y, z, yaw, pitch, dimension, uuid_tail, data_version=2975):
    return (integer("DataVersion", data_version)
            + tag(11, "UUID", pack(">iiiii", 4, 0, 0, 0, uuid_tail))
            + sequence("Pos", 6, [pack(">d", n) for n in (x, y, z)])
            + sequence("Rotation", 5, [pack(">f", n) for n in (yaw, pitch)])
            + text("Dimension", dimension))

def player_world(folder, embedded=False):
    players = folder / "playerdata"
    players.mkdir(parents=True, exist_ok=True)
    data = (text("LevelName", "player order fixture")
            + integer("version", 19133) + integer("DataVersion", 2975)
            + integer("SpawnX", 8) + integer("SpawnY", 64) + integer("SpawnZ", 8))
    if embedded:
        data += compound("Player", player_fields(3, 64, 5, 90, 5, "minecraft:the_nether", 3))
    (folder / "level.dat").write_bytes(gzip.compress(compound("", compound("Data", data)), mtime=0))
    old = players / "00000000-0000-0000-0000-000000000001.dat"
    new = players / "00000000-0000-0000-0000-000000000002.dat"
    old.write_bytes(gzip.compress(compound("", player_fields(8, 64, 8, 0, 0, "minecraft:the_nether", 1)), mtime=0))
    new.write_bytes(gzip.compress(compound("", player_fields(25, 70, 5, 30, -10, "minecraft:overworld", 2)), mtime=0))
    os.utime(old, (1700000000, 1700000000))
    os.utime(new, (1700086400, 1700086400))
    assert new.stat().st_mtime_ns - old.stat().st_mtime_ns >= 3600 * 10**9
    make_region(folder / "region", "minecraft:stone", True)
    make_region(folder / "DIM-1" / "region", "minecraft:netherrack")

player_world(p / "player-order")
player_world(p / "player-embedded", True)

def respawn_world(folder, dimension, embedded=False):
    folder.mkdir(parents=True, exist_ok=True)
    data = (text("LevelName", "1.21.9 respawn fixture")
            + integer("version", 19133) + integer("DataVersion", 4554)
            + compound("spawn", text("dimension", dimension),
                       tag(11, "pos", pack(">iiii", 3, 8, 81, 9)),
                       tag(5, "yaw", pack(">f", 0)), tag(5, "pitch", pack(">f", 0))))
    if embedded:
        data += compound("Player", player_fields(6, 81, 7, 0, 0, "minecraft:overworld", 4, 4554))
    (folder / "level.dat").write_bytes(gzip.compress(compound("", compound("Data", data)), mtime=0))
    make_region(folder / "region", "minecraft:stone", data_version=4554)
    if dimension == "minecraft:the_nether":
        make_region(folder / "DIM-1" / "region", "minecraft:netherrack", data_version=4554, y_pos=0,
                    biome="minecraft:nether_wastes", skylight=False)

respawn_world(p / "spawn-nether", "minecraft:the_nether")
respawn_world(p / "spawn-player", "minecraft:the_nether", True)
respawn_world(p / "spawn-unknown", "fixture:missing")

def modern_player_world(folder, singleplayer, variant=""):
    from uuid import UUID
    host = UUID("89abcdef-0123-4567-89ab-cdef76543210")
    guest = UUID("fedcba98-7654-4321-8123-456789abcdef")
    players = folder / "players" / "data"
    players.mkdir(parents=True, exist_ok=True)
    def uuid_tag(name, value):
        return tag(11, name, pack(">i", 4) + value.bytes)
    data = (text("LevelName", "modern player reference fixture")
            + integer("version", 19133) + integer("DataVersion", 5009)
            + compound("spawn", text("dimension", "minecraft:overworld"),
                       tag(11, "pos", pack(">iiii", 3, 8, 81, 9)),
                       tag(5, "yaw", pack(">f", 0)), tag(5, "pitch", pack(">f", 0))))
    if singleplayer:
        if variant == "malformed-length":
            data += tag(11, "singleplayer_uuid", pack(">i", 3) + host.bytes[:12])
        elif variant == "wrong-type":
            data += text("singleplayer_uuid", str(host))
        elif variant == "duplicate-invalid":
            data += uuid_tag("singleplayer_uuid", host) + sequence("singleplayer_uuid", 10, [text("value", str(host)) + b"\0"])
        else:
            if variant == "duplicate-valid":
                data += uuid_tag("singleplayer_uuid", guest)
            data += uuid_tag("singleplayer_uuid", host)
    level = compound("", compound("Data", data))
    if variant == "duplicate-data":
        level = compound("", compound("Data", data + uuid_tag("singleplayer_uuid", host)), compound("Data", data))
    (folder / "level.dat").write_bytes(gzip.compress(level, mtime=0))
    def write_player(uid, pos, rot, dimension, modified):
        file = players / (str(uid) + ".dat")
        fields = (integer("DataVersion", 5009) + uuid_tag("UUID", uid)
                  + sequence("Pos", 6, [pack(">d", n) for n in pos])
                  + sequence("Rotation", 5, [pack(">f", n) for n in rot])
                  + text("Dimension", dimension))
        file.write_bytes(gzip.compress(compound("", fields), mtime=0))
        os.utime(file, (modified, modified))
        return file
    old = write_player(host, (6, 65, 7), (90, 5), "minecraft:the_nether", 1700000000)
    new = write_player(guest, (11, 70, 5), (30, -10), "minecraft:overworld", 1700086400)
    if variant == "missing":
        old.unlink()
    elif variant == "corrupt":
        old.write_bytes(b"not a gzip player record")
    elif variant == "invalid-player":
        fields = (integer("DataVersion", 5009) + uuid_tag("UUID", host)
                  + sequence("Pos", 6, [pack(">d", n) for n in (6, 65, 7)])
                  + sequence("Rotation", 5, [pack(">f", n) for n in (90, 5)]))
        old.write_bytes(gzip.compress(compound("", fields), mtime=0))
    if old.exists():
        os.utime(old, (1700000000, 1700000000))
        assert new.stat().st_mtime_ns - old.stat().st_mtime_ns >= 3600 * 10**9
    make_region(folder / "dimensions" / "minecraft" / "overworld" / "region",
                "minecraft:stone", data_version=5009)
    make_region(folder / "dimensions" / "minecraft" / "the_nether" / "region",
                "minecraft:netherrack", data_version=5009, y_pos=0,
                biome="minecraft:nether_wastes", skylight=False)

modern_player_world(p / "modern-multiplayer", False)
modern_player_world(p / "modern-singleplayer", True)
for variant in ("missing", "corrupt", "invalid-player", "malformed-length", "wrong-type", "duplicate-invalid", "duplicate-valid"):
    modern_player_world(p / ("modern-" + variant), True, variant)
modern_player_world(p / "modern-duplicate-data", False, "duplicate-data")
