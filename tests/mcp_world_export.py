import argparse
import ctypes as C
import gzip
import json
from pathlib import Path
import struct
import tempfile
import time
import urllib.request
import zlib

def be(fmt, *values):
    return struct.pack(">" + fmt, *values)

def string(value):
    value = value.encode()
    return be("H", len(value)) + value

def tag(kind, name, payload):
    return bytes((kind,)) + string(name) + payload

def compound(*tags):
    return b"".join(tags) + b"\0"

def number(name, value, kind=3):
    return tag(kind, name, be({1:"b",2:"h",3:"i"}[kind], value))

def text(name, value):
    return tag(8, name, string(value))

def array(name, payload):
    return tag(7, name, be("i", len(payload)) + payload)

def container(name, *tags):
    return tag(10, name, compound(*tags))

def nlist(name, kind, entries=()):
    return tag(9, name, bytes((kind,)) + be("i", len(entries)) + b"".join(entries))

def root(*tags, name=""):
    return tag(10, name, compound(*tags))

def chunk(x, block, z=0):
    section = compound(
        number("Y", 4, 1),
        container("block_states", nlist("palette", 10, [compound(text("Name", block))])),
        container("biomes", nlist("palette", 8, [string("minecraft:plains")])),
        array("SkyLight", bytes([255]) * 2048),
        array("BlockLight", bytes(2048)))
    return root(number("DataVersion", 3700), number("xPos", x), number("zPos", z),
                number("yPos", -4), text("Status", "minecraft:full"),
                nlist("sections", 10, [section]), nlist("block_entities", 10))

def lz4_stream(data):
    try:
        lz = C.CDLL("liblz4.so.1")
        hashlib = C.CDLL("libxxhash.so.0")
    except OSError:
        import lz4.block
        import xxhash
        payload = lz4.block.compress(data, store_size=False)
        count = len(payload)
        assert 0 < count < len(data) <= 65536
        assert lz4.block.decompress(payload, uncompressed_size=len(data)) == data
        checksum = xxhash.xxh32(data, seed=0x9747b28c).intdigest() & 0xfffffff
    else:
        lz.LZ4_compressBound.argtypes = [C.c_int]
        lz.LZ4_compressBound.restype = C.c_int
        lz.LZ4_compress_default.argtypes = [C.c_void_p, C.c_void_p, C.c_int, C.c_int]
        lz.LZ4_compress_default.restype = C.c_int
        lz.LZ4_decompress_safe.argtypes = [C.c_void_p, C.c_void_p, C.c_int, C.c_int]
        lz.LZ4_decompress_safe.restype = C.c_int
        hashlib.XXH32.argtypes = [C.c_void_p,C.c_size_t,C.c_uint32]
        hashlib.XXH32.restype = C.c_uint32
        dest = C.create_string_buffer(lz.LZ4_compressBound(len(data)))
        count = lz.LZ4_compress_default(data, dest, len(data), len(dest))
        assert 0 < count < len(data) <= 65536
        payload = dest.raw[:count]
        check = C.create_string_buffer(len(data))
        assert lz.LZ4_decompress_safe(payload, check, count, len(data)) == len(data)
        assert check.raw == data
        checksum = hashlib.XXH32(data, len(data), 0x9747b28c) & 0xfffffff
    header = lambda method, c, o, h: b"LZ4Block" + struct.pack("<BIII", method, c, o, h)
    return header(0x26, count,len(data), checksum) + payload + header(0x16,0,0,0)

def world_bytes():
    level = root(container("Data",
              number("version", 19133), number("DataVersion", 3700),
              text("LevelName","Minions LZ4 QA"),
              number("SpawnX", 15), number("SpawnY", 81), number("SpawnZ", 8)))
    inline = lz4_stream(chunk(0,"minecraft:stone"))
    external = lz4_stream(chunk(1,"minecraft:gold_block"))
    assert len(inline) < 4091
    region = bytearray(4*4096)
    region[0:4] = be("I", (2 << 8) | 1)
    region[4:8] = be("I", (3 << 8) | 1)
    record = be("I",len(inline)+1)+bytes([4])+inline
    region[8192:8192+len(record)] = record
    region[12288:12293] = be("I", 1) + bytes([132])
    for slot in range(128, 256):
        payload = chunk(slot % 32, "minecraft:stone", slot // 32)
        record = be("I", len(payload) + 1) + bytes([3]) + payload
        sector = len(region) // 4096
        count = (len(record) + 4095) // 4096
        region[slot * 4:slot * 4 + 4] = be("I", (sector << 8) | count)
        region.extend(record + bytes(count * 4096 - len(record)))
    assert len(region) >= 1024 * 1024
    return level, region, external

def schematic_bytes():
    size = 32*16*16
    indices = (bytes([1])*16 + bytes([2])*16)*16*16
    assert len(indices)==size
    return root(container("Schematic", number("Version",3), number("DataVersion",3700),
                number("Width",32,2), number("Height",16,2), number("Length",16,2),
                tag(11,"Offset", be("iiii",3,0,0,0)),
                container("Blocks",
                  container("Palette",number("minecraft:air",0),number("minecraft:stone",1),number("minecraft:gold_block",2)),
                  array("Data",indices), nlist("BlockEntities",10)),
                nlist("Entities",10)))

def create_fixture(base):
    world = base / "minions-lz4"
    region_dir = world / "region"
    region_dir.mkdir(parents=True)
    level, region, external = world_bytes()
    (world / "level.dat").write_bytes(gzip.compress(level, mtime=0))
    (region_dir / "r.0.0.mca").write_bytes(region)
    (region_dir / "c.1.0.mcc").write_bytes(external)
    schem = base / "two-chunks.schem"
    schem.write_bytes(gzip.compress(schematic_bytes(),mtime=0))
    return world,schem

def read_nbt(data):
    pos = 0
    def scalar(fmt):
        nonlocal pos
        size = struct.calcsize(">" + fmt)
        result = struct.unpack_from(">" + fmt, data, pos)[0]
        pos += size
        return result
    def take(size):
        nonlocal pos
        assert size >= 0 and pos + size <= len(data)
        result = data[pos:pos+size]
        pos += size
        return result
    def readstr():
        return take(scalar("H")).decode()
    def value(kind):
        if kind in (1,2,3,4,5,6):
            return scalar({1:"b",2:"h",3:"i",4:"q",5:"f",6:"d"}[kind])
        if kind == 7:
            return take(scalar("i"))
        if kind == 8:
            return readstr()
        if kind == 9:
            child, count = scalar("B"), scalar("i")
            return [value(child) for _ in range(count)]
        if kind == 10:
            result = {}
            while True:
                child = scalar("B")
                if not child:
                    return result
                key = readstr()
                result[key] = value(child)
        if kind in (11,12):
            return [scalar("i" if kind == 11 else "q") for _ in range(scalar("i"))]
        raise AssertionError(kind)
    assert scalar("B")==10
    readstr()
    result=value(10)
    assert pos==len(data)
    return result

def validate_schematic(path):
    data=read_nbt(gzip.decompress(path.read_bytes()))["Schematic"]
    assert data["Version"]==3 and data["DataVersion"]>=3700,data
    assert (data["Width"],data["Height"],data["Length"])==(32,16,16),data
    blocks=data["Blocks"]
    palette={v:k for k,v in blocks["Palette"].items()}
    indices=[]
    pending=shift=0
    for byte in blocks["Data"]:
        pending |= (byte & 127) << shift
        if byte & 128:
            shift += 7
        else:
            indices.append(pending)
            pending=shift=0
    assert not shift and len(indices)==8192
    expected=["minecraft:stone"]*16 + ["minecraft:gold_block"]*16
    assert [palette[i] for i in indices]==expected*16*16

def add_old_attachment_fixture(world):
    entries = []
    for i, (entity, x, z) in enumerate((("minecraft:item_frame", 5, 5), ("minecraft:glow_item_frame", 9, 9))):
        entries.append(compound(
            text("id", entity),
            tag(11, "UUID", be("iiiii", 4, 0, 0, 0, i + 1)),
            nlist("Pos", 6, [be("d", x + 0.5), be("d", 80.03125), be("d", z + 0.5)]),
            nlist("Motion", 6, [be("d", 0)] * 3),
            nlist("Rotation", 5, [be("f", 0), be("f", -90)]),
            number("TileX", x), number("TileY", 80), number("TileZ", z),
            number("Facing", 1, 1), number("ItemRotation", 0, 1),
            tag(5, "ItemDropChance", be("f", 1))))
    chunk = root(number("DataVersion", 3700),
                 tag(11, "Position", be("iii", 2, 0, 0)),
                 nlist("Entities", 10, entries))
    payload = bytes([2]) + zlib.compress(chunk)
    record = be("I", len(payload)) + payload
    sectors = (len(record) + 4095) // 4096
    region = bytearray(8192)
    region[:4] = be("I", (2 << 8) | sectors)
    region.extend(record + bytes(sectors * 4096 - len(record)))
    folder = world / "entities"
    folder.mkdir()
    (folder / "r.0.0.mca").write_bytes(region)

def exercise(world, generated, port, project):
    rid = 0
    def call(tool, /, expect_error=False, **args):
        nonlocal rid
        rid += 1
        payload = json.dumps({"jsonrpc":"2.0","id":rid,"method":"tools/call","params":{"name":tool,"arguments":args}}).encode()
        req = urllib.request.Request(f"http://127.0.0.1:{port}/mcp",payload,headers={"Content-Type":"application/json","Accept":"application/json"})
        with urllib.request.urlopen(req, timeout=120) as response:
            reply=json.load(response)
        assert "error" not in reply, reply
        result=reply["result"]
        assert result.get("isError",False)==expect_error,result
        if expect_error:
            return result
        return json.loads(result["content"][0]["text"])
    assert call("get_app_state")["assets_ready"]
    call("project_action",action="new",name="schematic-test",folder=str(project))
    validate_schematic(generated)
    original_files={p:p.read_bytes() for p in world.rglob("*") if p.is_file()}
    before=call("get_app_state")
    schem=generated.with_name("exported-world.schem")
    args={"world_path":str(world), "dimension":"overworld", "start":[0,64,0], "end":[32,80,16], "output_path":str(schem)}
    result=call("export_world_schematic",**args)
    assert result["saved"] and Path(result["path"])==schem,result
    validate_schematic(schem)
    saved=schem.read_bytes()
    call("export_world_schematic",expect_error=True,**args)
    assert schem.read_bytes()==saved
    after=call("get_app_state")
    for key in ("project_name","project_folder","project_file","project_changed","timeline_count","selected_save_ids","timeline_marker","window_state","active_camera_save_id"):
        assert before.get(key)==after.get(key),(key,before.get(key),after.get(key))
    assert all(p.read_bytes()==data for p,data in original_files.items())
    result=call("import_asset_to_scene",path=str(schem))
    assert result["ok"] and result["created_count"]>=1 and result["created_timelines"],result
    deadline=time.monotonic()+60
    while time.monotonic()<deadline:
        resources=call("list_resources")["resources"]
        matches=[r for r in resources if Path(r["filename"]).name==schem.name]
        if matches and any(r["ready"] for r in matches):
            break
        time.sleep(.25)
    else:
        raise AssertionError(("schematic did not become ready",resources))
    saved_project = call("project_action",action="save")
    assert saved_project["saved"], saved_project
    print("schematic fixture imported, instantiated and saved")

    scene = Path(saved_project["path"])
    document = json.loads(scene.read_text(encoding="utf-8"))
    entries = [resource for resource in document["resources"]
               if Path(resource["filename"]).name == schem.name]
    assert len(entries) == 1, entries
    entry = entries[0]
    assert entry["type"] == "schematic", entry
    snapshot = project / entry["filename"]
    assert snapshot.is_file()
    validate_schematic(snapshot)
    snapshot_bytes = snapshot.read_bytes()
    entry.update(type="from_world", world_name="Minions archive",
                 world_regions_dir=str(world / "region"),
                 world_box_start=[0,64,0], world_box_end=[32,80,16])
    archived_scene = project / "archived-world.miproject"
    archived_scene.write_text(json.dumps(document), encoding="utf-8")
    assert call("project_action",action="open",path=str(archived_scene))["loaded"]

    def wait_archived(expected_path):
        deadline = time.monotonic()+60
        while time.monotonic()<deadline:
            state = call("get_app_state")
            if (state["assets_ready"] and not state["window_state"]
                    and state["render_queue"]["editor_idle"]
                    and Path(state["project_file"]).resolve() == expected_path.resolve()):
                resources = call("list_resources")["resources"]
                found = [resource for resource in resources if resource["filename"] == entry["filename"]]
                if len(found) == 1 and found[0]["ready"]:
                    return found[0]
            time.sleep(.25)
        raise AssertionError(("world snapshot did not become ready", expected_path))

    original_resource = wait_archived(archived_scene)
    assert snapshot.read_bytes() == snapshot_bytes
    assert call("project_action",action="save")["saved"]
    source_project_bytes = archived_scene.read_bytes()
    archived_document = json.loads(source_project_bytes)
    [archived_entry] = [resource for resource in archived_document["resources"]
                        if resource["filename"] == entry["filename"]]
    assert archived_entry["type"] == "from_world", archived_entry
    assert snapshot.read_bytes() == snapshot_bytes
    source_files = {p:p.read_bytes() for p in project.rglob("*") if p.is_file()}
    # The local snapshot is usable even while the original world is unavailable.
    region_dir = world / "region"
    offline_dir = world / "offline-region"
    region_dir.rename(offline_dir)
    try:
        destination = project.parent / "archived-copy"
        destination.mkdir()
        clone_project = destination / "copy.miproject"
        # Prepare any unrelated resource files so only the archived snapshot is missing.
        for resource in archived_document["resources"]:
            if resource["filename"] == entry["filename"]:
                continue
            local = project / resource["filename"]
            if local.is_file():
                target = destination / resource["filename"]
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(local.read_bytes())
        before_copy = call("get_app_state")
        failure = call("project_action",action="save",path=str(clone_project),expect_error=True)
        assert entry["filename"] in failure["content"][0]["text"], failure
        assert not clone_project.exists()
        after_copy = call("get_app_state")
        assert after_copy == before_copy, (before_copy, after_copy)
        assert all(path.read_bytes() == data for path,data in source_files.items())
        clone_snapshot = destination / entry["filename"]
        clone_snapshot.parent.mkdir(parents=True, exist_ok=True)
        clone_snapshot.write_bytes(snapshot_bytes)
        cache = Path(str(snapshot) + ".meshcache")
        if cache.is_file():
            Path(str(clone_snapshot) + ".meshcache").write_bytes(cache.read_bytes())
        assert call("project_action",action="save",path=str(clone_project))["saved"]
        assert clone_project.is_file() and clone_snapshot.read_bytes() == snapshot_bytes
        after_copy = call("get_app_state")
        assert after_copy == before_copy, (before_copy, after_copy)
        assert all(path.read_bytes() == data for path,data in source_files.items())
        assert call("project_action",action="open",path=str(clone_project))["loaded"]
        assert wait_archived(clone_project)["type_id"] == original_resource["type_id"]
        assert clone_snapshot.read_bytes() == snapshot_bytes
        assert snapshot.read_bytes() == snapshot_bytes and archived_scene.read_bytes() == source_project_bytes
    finally:
        offline_dir.rename(region_dir)
    print("world snapshot copy requires local data and reopens with original world offline")

    add_old_attachment_fixture(world)
    before=call("get_app_state")
    original_files={p:p.read_bytes() for p in world.rglob("*") if p.is_file()}
    attachment_path=generated.with_name("attached-entities.schem")
    args={"world_path":str(world), "dimension":"overworld", "start":[2,64,3], "end":[16,81,16],
          "output_path":str(attachment_path)}
    assert call("export_world_schematic", **args)["saved"]
    exported=read_nbt(gzip.decompress(attachment_path.read_bytes()))["Schematic"]
    assert (exported["Width"],exported["Height"],exported["Length"])==(14,17,13)
    by_id={entity["Id"]: entity for entity in exported["Entities"]}
    assert len(by_id)==2,by_id
    for entity_id,x,z in (("minecraft:item_frame",5,5),("minecraft:glow_item_frame",9,9)):
        entity=by_id[entity_id]
        assert entity["Pos"]==[x-2+0.5,16.03125,z-3+0.5],entity
        payload=entity["Data"]
        assert (payload["TileX"],payload["TileY"],payload["TileZ"])==(x-2,16,z-3),payload
        assert payload["Facing"]==1 and payload["ItemDropChance"]==1,payload
    assert all(p.read_bytes()==data for p,data in original_files.items())
    after=call("get_app_state")
    for key in ("project_name","project_folder","project_file","project_changed","timeline_count","selected_save_ids","timeline_marker","window_state","active_camera_save_id"):
        assert before.get(key)==after.get(key),(key,before.get(key),after.get(key))
    print("legacy attachment anchors localized in modern schematic")

    def copy_region(target):
        target.mkdir(parents=True)
        for name in ("r.0.0.mca", "c.1.0.mcc"):
            (target / name).write_bytes((world / "region" / name).read_bytes())

    def check_dimensions(label, save, dimensions):
        original_files={p:p.read_bytes() for p in save.rglob("*") if p.is_file()}
        before=call("get_app_state")
        for dimension, exists in dimensions.items():
            dest=generated.with_name(label+"-"+dimension+".schem")
            result=call("export_world_schematic", world_path=str(save), dimension=dimension,
                        start=[0,64,0], end=[32,80,16], output_path=str(dest),
                        expect_error=not exists)
            if exists:
                assert result["saved"], result
                validate_schematic(dest)
            else:
                assert not dest.exists()
        assert all(p.read_bytes()==data for p,data in original_files.items())
        after=call("get_app_state")
        for key in ("project_name","project_folder","project_file","project_changed","timeline_count","selected_save_ids","timeline_marker","window_state","active_camera_save_id"):
            assert before.get(key)==after.get(key),(key,before.get(key),after.get(key))

    for path in ("dimensions/minecraft/custom/region", "DIM-1/region", "DIM1/region"):
        copy_region(world / path)
    pack=world / "datapacks/custom"
    dimension_json=pack / "data/minecraft/dimension/custom.json"
    dimension_json.parent.mkdir(parents=True)
    (pack / "pack.mcmeta").write_text(json.dumps({"pack":{"pack_format":26,"description":"world layout fixture"}}))
    dimension_json.write_text(json.dumps({"type":"minecraft:overworld","generator":{"type":"minecraft:noise",
                              "biome_source":{"type":"minecraft:multi_noise","preset":"minecraft:overworld"},
                              "settings":"minecraft:overworld"}}))
    all_dimensions={"overworld":True, "the_nether":True, "the_end":True}
    check_dimensions("datapack", world, all_dimensions)

    # source layouts can coexist in an archived or partially migrated save
    (world / "DIM-1").rename(world / "dimensions/minecraft/the_nether")
    check_dimensions("mixed", world, all_dimensions)
    (world / "dimensions/minecraft/the_end/region").mkdir(parents=True)
    check_dimensions("empty-new", world, {**all_dimensions, "the_end":False})

    modern=world.with_name("minions-modern-layout")
    for dimension in all_dimensions:
        copy_region(modern / "dimensions/minecraft" / dimension / "region")
    level=root(container("Data", number("version",19133), number("DataVersion",5009),
                         text("LevelName","Minions modern layout"),
                         container("spawn", text("dimension","minecraft:overworld"),
                                   tag(11,"pos",be("iiii",3,15,81,8)))))
    (modern / "level.dat").write_bytes(gzip.compress(level,mtime=0))
    check_dimensions("modern", modern, all_dimensions)
    print("old, mixed, and modern vanilla dimension paths verified")

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--output",type=Path)
    parser.add_argument("--disposable-editor",type=int)
    opts=parser.parse_args()
    if opts.output:
        opts.output.mkdir(parents=True,exist_ok=True)
        world,schem=create_fixture(opts.output)
        print(world,schem)
    if opts.disposable_editor:
        with tempfile.TemporaryDirectory(prefix="minions-world-qa-") as tmp:
            base=Path(tmp)
            world,schem=create_fixture(base)
            project=base/"project";project.mkdir()
            exercise(world,schem,opts.disposable_editor,project)
    elif not opts.output:
        parser.error("provide --output or --disposable-editor")

if __name__ == "__main__":
    main()
