import gzip
from pathlib import Path
import random
import sys

from mcp_world_export import array, be, compound, container, nlist, number, root, tag, text

base = Path(sys.argv[1]).resolve()
assert base.is_dir()
width, height, length = 16, 26, 16
blocks = bytearray(bytes([1]) * (width * length) + bytes(width * length * (height - 1)))
for x in (5, 8, 11):
    blocks[16 * width * length + 9 * width + x] = 1
blocks = bytes(blocks)
for label in ("sync", "async"):
    modern = label == "async"
    entities = []
    for x, item, rotation in ((5.5, "apple", 3), (8.5, "diamond", 5), (11.5, None, 0)):
        payload = [text("id", "minecraft:item_frame"), number("Facing", 3, 1)]
        if item is not None:
            stack = [text("id", "minecraft:" + item)]
            stack.append(number("count", 1) if modern else number("Count", 1, 1))
            payload += [number("ItemRotation", rotation, 1), container("Item", *stack)]
        entities.append(compound(text("Id", "minecraft:item_frame"),
                                 nlist("Pos", 6, [be("d", value) for value in (x, 16.5, 10.03125)]),
                                 container("Data", *payload)))
    schematic = container("Schematic", number("Version", 3), number("DataVersion", 5009 if modern else 3700),
                          number("Width", width, 2), number("Height", height, 2), number("Length", length, 2),
                          tag(11, "Offset", be("iiii", 3, 0, 0, 0)),
                          container("Blocks", container("Palette", number("minecraft:air", 0), number("minecraft:stone", 1)),
                                    array("Data", blocks), nlist("BlockEntities", 10)),
                          nlist("Entities", 10, entities))
    padding = () if not modern else (array("minions_fixture_padding", random.Random(314159).randbytes(65536)),)
    data = gzip.compress(root(schematic, *padding), mtime=0)
    assert (len(data) > 50 * 1024) == modern
    (base / (label + ".schem")).write_bytes(data)
