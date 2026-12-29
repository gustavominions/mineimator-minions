import struct
import zlib


def png_corner(png):
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    offset = 8
    data = []
    channels = 0
    while offset + 12 <= len(png):
        size, kind = struct.unpack_from(">I4s", png, offset)
        chunk = png[offset + 8:offset + 8 + size]
        assert len(chunk) == size
        if kind == b"IHDR":
            width, height, bits, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", chunk)
            assert width > 0 and height > 0 and (bits, compression, filtering, interlace) == (8, 0, 0, 0)
            channels = {2: 3, 6: 4}[color]
        elif kind == b"IDAT":
            data.append(chunk)
        elif kind == b"IEND":
            break
        offset += 12 + size
    assert channels and data
    row = zlib.decompress(b"".join(data))
    assert row[0] <= 4 and len(row) == height * (1 + width * channels)
    pixel = tuple(row[1:1 + channels])
    return pixel if channels == 4 else (*pixel, 255)
