"""Verify generated OBJ/PNG samples against World.tcterrain and adjacent tiles."""
import argparse
from pathlib import Path
from struct import iter_unpack, unpack_from
import zlib

PALETTE = [(82, 132, 72), (167, 130, 85), (116, 121, 129), (226, 232, 235)]


def pixels(path):
    # TomCat's PngWriter emits RGBA8 scanlines with filter 0.
    data = path.read_bytes()
    if unpack_from(">IIBB", data, 16) != (65, 65, 8, 6):
        raise ValueError(f"unexpected dimensions or format in {path}")
    chunks = bytearray()
    offset = 8
    while offset < len(data):
        size, tag = unpack_from(">I4s", data, offset)
        if tag == b"IDAT":
            chunks.extend(data[offset+8:offset+8+size])
        offset += 12 + size
    raw = zlib.decompress(chunks)
    if len(raw) != 261*65 or any(raw[::261]):
        raise ValueError(f"unexpected PNG encoding in {path}")
    return [tuple(raw[i:i+4]) for row in range(65) for i in range(row*261+1, (row+1)*261, 4)]


def check(folder):
    source = (folder/"World.tcterrain").read_bytes()
    if source[:4] != b"TCT1" or len(source) != 4+129*129*6:
        raise ValueError("invalid terrain")
    samples = list(iter_unpack("<H4B", source[4:]))
    shared = {}
    comparisons = 0
    for tx, tz in [(0,0), (1,0), (0,1), (1,1)]:
        tile = folder/f"Tile{tx}{tz}"
        colors = pixels(tile.with_suffix(".png"))
        lines = tile.with_suffix(".obj").read_text(encoding="ascii").splitlines()
        def values(tag):
            return [tuple(map(float, line.split()[1:])) for line in lines if line.startswith(tag+" ")]
        points, normals, uv = values("v"), values("vn"), values("vt")
        if any(len(group) != 65*65 for group in (points, normals, uv)):
            raise ValueError(f"incomplete mesh {tile}")
        for i, (px, height, pz) in enumerate(points):
            z, x = divmod(i, 65)
            gx, gz = tx*64+x, tz*64+z
            cm, *weights = samples[gz*129+gx]
            if (px, pz) != (4*x, 4*z) or abs(height*100-cm) > 0.01 or sum(weights) != 255:
                raise ValueError(f"bad height or weights at {gx}, {gz}")
            rgb = tuple((127+sum(w*c for w, c in zip(weights, channel)))//255
                        for channel in zip(*PALETTE))
            u, v = uv[i]
            if (int(u*65), int((1-v)*65)) != (x, z) or colors[i] != (*rgb, 255):
                raise ValueError(f"texture mismatch at {tile} {x}, {z}")
            if x in (0, 64) or z in (0, 64):
                point = (height, normals[i], colors[i])
                # At the centre there are four shared edges, one per neighbour pair.
                if gx == 64:
                    comparisons += int(tx == 1)
                if gz == 64:
                    comparisons += int(tz == 1)
                if shared.setdefault((gx,gz), point) != point:
                    raise ValueError(f"seam at {gx}, {gz}")
    print(f"Verified 16900 tile samples and {comparisons} shared edge pairs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    check(parser.parse_args().folder)
