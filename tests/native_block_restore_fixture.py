import gzip
import struct
import sys
from pathlib import Path

def s(v):
    b=v.encode()
    return struct.pack(">H",len(b))+b

def tag(t,n,v):
    return bytes([t])+s(n)+v

def num(n,v):
    return tag(3,n,struct.pack(">i",v))

def text(n,v):
    return tag(8,n,s(v))

def comp(*v):
    return b"".join(v)+b"\0"

def named(n,*v):
    return tag(10,n,comp(*v))

def seq(n,t,v):
    return tag(9,n,bytes([t])+struct.pack(">i",len(v))+b"".join(v))

def xyz(n,vals):
    return seq(n,3,[struct.pack(">i",v) for v in vals])

def write(path,blocks):
    palette=[]
    for name in blocks:
        extra=(named("Properties",text("level","0")), ) if name in ("water","lava") else ()
        palette.append(comp(text("Name","minecraft:"+name),*extra))
    entries=[comp(num("state",i),xyz("pos",(i,0,0))) for i in range(len(blocks))]
    data=tag(10,"",comp(num("DataVersion",3700),xyz("size",(len(blocks),1,1)),
        seq("palette",10,palette),seq("blocks",10,entries),seq("entities",10,[])))
    path.write_bytes(gzip.compress(data,mtime=0))

directory=Path(sys.argv[1])
directory.mkdir(parents=True,exist_ok=True)
write(directory/"solid.nbt",["stone","glass","lava"])
write(directory/"water.nbt",["water"])
write(directory/"mixed.nbt",["stone","water","glass"])
