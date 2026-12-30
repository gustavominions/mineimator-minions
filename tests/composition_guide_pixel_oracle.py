import argparse
import json
import math
from pathlib import Path
import struct
import zlib

parser = argparse.ArgumentParser(description="native compositor guide geometry and presentation")
parser.add_argument("capture_dir", type=Path)
opts = parser.parse_args()

def decode(image):
    assert image.startswith(b"\x89PNG\r\n\x1a\n")
    offset = 8
    compressed = bytearray()
    while offset < len(image):
        length, tag = struct.unpack(">I4s", image[offset:offset + 8])
        data = image[offset + 8:offset + 8 + length]
        if tag == b"IHDR":
            width, height, depth, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", data)
        elif tag == b"IDAT":
            compressed.extend(data)
        offset += length + 12
    assert (depth, compression, filtering, interlace) == (8, 0, 0, 0) and color in (2, 6)
    channels = 4 if color == 6 else 3
    stride = width * channels
    raw = zlib.decompress(compressed)
    assert len(raw) == height * (stride + 1)
    rows = []
    prev = bytearray(stride)
    for y in range(height):
        method = raw[y * (stride + 1)]
        assert method <= 4
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            if method == 0:
                break
            a = row[x - channels] if x >= channels else 0
            b = prev[x]
            c = prev[x - channels] if x >= channels else 0
            if method == 1:
                add = a
            elif method == 2:
                add = b
            elif method == 3:
                add = (a + b) // 2
            else:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                add = a if pa <= pb and pa <= pc else b if pb <= pc else c
            row[x] = (row[x] + add) & 255
        rows.append(bytes(row))
        prev = row
    return width, height, channels, rows


def expected(meta):
    x, y, w, h = [meta[k] for k in ("x", "y", "w", "h")]
    cx, cy = x + w / 2, y + h / 2
    if meta["mode"] == 4:
        lines = [(cx, y, cx, y + h), (x, cy, x + w, cy)]
    else:
        def rectangle(width, height):
            l, r = cx - width / 2, cx + width / 2
            u, b = cy - height / 2, cy + height / 2
            return [(l,u,r,u), (r,u,r,b), (r,b,l,b), (l,b,l,u)]
        if meta["mode"] == 5:
            lines = rectangle(w*.9,h*.9) + rectangle(w*.8,h*.8)
        elif w/h < 2.39:
            lines = rectangle(w,w/2.39)
        else:
            lines = rectangle(h*2.39,h)
    sx, sy = meta["pixel_w"]/meta["window_w"], meta["pixel_h"]/meta["window_h"]
    return [(x1*sx,y1*sy,x2*sx,y2*sy) for x1,y1,x2,y2 in lines], (sx,sy)


def observe(mode):
    base_dir = opts.capture_dir
    mode_id = {"center":4,"safe_area":5,"cinema":6}[mode]
    present = decode((base_dir / f"{mode_id}-present.png").read_bytes())
    for view in ("main", "second"):
        base = base_dir / f"{mode_id}-{view}"
        meta = json.loads(base.with_suffix(".json").read_text())
        before = decode(Path(str(base)+"-before.png").read_bytes())
        after = decode(Path(str(base)+"-after.png").read_bytes())
        width,height,c,old = before
        w,h,d,new = after
        pw,ph,pd,final = present
        assert (width,height,c)==(w,h,d)==(pw,ph,pd)==(meta["pixel_w"],meta["pixel_h"],c)
        assert meta["view"] == view and meta["mode"] == mode_id and meta["alpha"] > 0
        lines, scale = expected(meta)
        tolerance = max(2, math.ceil(max(scale)) + 1)
        assert abs(meta["w"] - meta["h"]) <= 1, ("square camera gate expected", meta)
        for x1,y1,x2,y2 in lines:
            assert min(x1,x2,y1,y2) >= tolerance and max(x1,x2) <= width-tolerance and max(y1,y2) <= height-tolerance, ("guide must be inside native window", meta, lines)
        coverage = [[False]*4 for _ in lines]
        visible = 0
        changed = 0
        for y,(prior,post) in enumerate(zip(old,new)):
            if prior == post:
                continue
            for x in range(width):
                p = x*c
                a,b = prior[p:p+3],post[p:p+3]
                if a == b:
                    continue
                changed += 1
                matches=[]
                for i,(x1,y1,x2,y2) in enumerate(lines):
                    if x1 == x2:
                        on = abs(x+.5-x1)<=tolerance and min(y1,y2)-tolerance<=y+.5<=max(y1,y2)+tolerance
                        along=(y+.5-min(y1,y2))/abs(y2-y1)
                    else:
                        on = abs(y+.5-y1)<=tolerance and min(x1,x2)-tolerance<=x+.5<=max(x1,x2)+tolerance
                        along=(x+.5-min(x1,x2))/abs(x2-x1)
                    if on:
                        matches.append(i)
                        coverage[i][min(3,max(0,int(along*4)))] = True
                assert matches, (mode,view,"unexpected changed pixel outside guide",x,y,lines,meta)
                if b == final[y][p:p+3] and a != b:
                    visible += 1
        print("native guide",mode,view,"changed",changed,"presented",visible,"coverage",coverage,"rect",meta,flush=True)
        assert changed and visible and all(all(quarter) for quarter in coverage), (mode,view,coverage,visible)


for mode in ("center", "safe_area", "cinema"):
    observe(mode)
print("native composition guides presented with exact line geometry", flush=True)
