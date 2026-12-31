import struct
import sys
from pathlib import Path

def chunk(tag, data):
    return tag + struct.pack("<I", len(data)) + data + b"\0"*(len(data)&1)
def listing(kind, data):
    return chunk(b"LIST",kind+data)
width,height,frames,rate=32,16,240,120
stride=(width*3+3)&~3
size=stride*height
avih=struct.pack("<14I",1000000//rate,size*rate,0,0x10,frames,0,1,size,width,height,0,0,0,0)
strh=struct.pack("<4s4sIHH8I4h",b"vids",b"DIB ",0,0,0,0,1,rate,0,frames,size,0xffffffff,0,0,0,width,height)
strf=struct.pack("<IiiHHIIiiII",40,width,height,1,24,0,size,0,0,0,0)
header=listing(b"hdrl",chunk(b"avih",avih)+listing(b"strl",chunk(b"strh",strh)+chunk(b"strf",strf)))
pieces=[]; index=[]; offset=4
for t in range(frames):
    pixels=bytes(v for y in range(height) for x in range(width)
                 for v in ((t+3*x)&255,(2*t+5*y)&255,(3*t+x+y)&255))
    assert len(pixels)==size
    frame=chunk(b"00db",pixels)
    index.append(struct.pack("<4sIII",b"00db",0x10,offset,len(pixels)))
    pieces.append(frame);offset+=len(frame)
content=chunk(b"RIFF",b"AVI "+header+listing(b"movi",b"".join(pieces))+chunk(b"idx1",b"".join(index)))
if len(sys.argv)==2:
    Path(sys.argv[1]).write_bytes(content)
else:
    sys.stdout.buffer.write(content)
