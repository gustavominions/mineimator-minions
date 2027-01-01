import gzip
from pathlib import Path
import random
import sys

from mcp_world_export import array, be, compound, container, nlist, number, root, tag, text

base = Path(sys.argv[1]).resolve()
assert base.is_dir()
width, height, length = 16, 26, 16
blocks = bytes([1]) * (width * length) + bytes(width * length * (height - 1))
for label in ("sync", "async"):
    modern = label == "async"
    stack = (text("id", "minecraft:apple"), number("count", 1)) if modern else (
        text("id", "minecraft:apple"), number("Count", 1, 1))
    frame = compound(text("Id", "minecraft:item_frame"),
                     nlist("Pos", 6, [be("d", value) for value in (11.5, 16.5, 10.03125)]),
                     container("Data", text("id", "minecraft:item_frame"), number("Facing", 3, 1),
                               number("ItemRotation", 3, 1), container("Item", *stack)))
    schematic = container("Schematic", number("Version", 3), number("DataVersion", 5009 if modern else 3700),
                          number("Width", width, 2), number("Height", height, 2), number("Length", length, 2),
                          tag(11, "Offset", be("iiii", 3, 0, 0, 0)),
                          container("Blocks", container("Palette", number("minecraft:air", 0), number("minecraft:stone", 1)),
                                    array("Data", blocks), nlist("BlockEntities", 10)),
                          nlist("Entities", 10, [frame]))
    padding = () if not modern else (array("minions_fixture_padding", random.Random(314159).randbytes(65536)),)
    data = gzip.compress(root(schematic, *padding), mtime=0)
    assert (len(data) > 50*1024) == modern
    (base / (label + ".schem")).write_bytes(data)
