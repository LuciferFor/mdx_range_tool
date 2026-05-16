from __future__ import annotations

import struct
from pathlib import Path


ROOT = Path(__file__).resolve().parent


def make_mdx(path: Path, vertices: list[tuple[float, float, float]]) -> None:
    """Create a tiny MDX-like file with one GEOS geoset and one VRTX chunk.

    The file is intentionally minimal: it includes only the parts needed by
    mdx-range's geometry parser. It is not meant to be imported into Warcraft III.
    """

    vrtx = b"VRTX" + struct.pack("<I", len(vertices))
    for x, y, z in vertices:
        vrtx += struct.pack("<fff", x, y, z)

    geoset_size = 4 + len(vrtx)
    geoset = struct.pack("<I", geoset_size) + vrtx
    geos = b"GEOS" + struct.pack("<I", len(geoset)) + geoset
    path.write_bytes(b"MDLX" + geos)


def make_circle_blp(path: Path, size: int = 128, radius_px: int = 56) -> None:
    """Create a simple BLP1 paletted texture with alpha outside a circle."""

    path.parent.mkdir(parents=True, exist_ok=True)
    pixel_count = size * size
    palette = bytearray()
    for i in range(256):
        palette += bytes((255, 255, 255, 255))

    indices = bytes([1]) * pixel_count
    alpha = bytearray(pixel_count)
    center = (size - 1) / 2.0
    for y in range(size):
        for x in range(size):
            dx = x - center
            dy = y - center
            alpha[y * size + x] = 255 if (dx * dx + dy * dy) ** 0.5 <= radius_px else 0

    mip_offset = 156 + len(palette)
    mip_size = len(indices) + len(alpha)
    header = bytearray()
    header += b"BLP1"
    header += struct.pack("<I", 1)  # paletted/uncompressed
    header += struct.pack("<I", 8)  # alpha bits
    header += struct.pack("<I", size)
    header += struct.pack("<I", size)
    header += struct.pack("<I", 4)
    header += struct.pack("<I", 1)
    offsets = [0] * 16
    sizes = [0] * 16
    offsets[0] = mip_offset
    sizes[0] = mip_size
    header += struct.pack("<16I", *offsets)
    header += struct.pack("<16I", *sizes)
    path.write_bytes(bytes(header) + bytes(palette) + indices + bytes(alpha))


def make_textured_quad_mdx(path: Path, texture_name: bytes = b"war3mapImported\\circle.blp") -> None:
    """Create a minimal textured 940x940 quad using war3mapImported/circle.blp."""

    tex_record = struct.pack("<I", 0)
    tex_record += texture_name + bytes(260 - len(texture_name))
    tex_record += struct.pack("<I", 0)
    texs = b"TEXS" + struct.pack("<I", len(tex_record)) + tex_record

    layer = struct.pack("<IIIIII f", 28, 4, 0, 0, 0, 0, 1.0)
    material = struct.pack("<III", 48, 0, 0) + b"LAYS" + struct.pack("<I", 1) + layer
    mtls = b"MTLS" + struct.pack("<I", len(material)) + material

    vertices = [(-470.0, -470.0, 0.0), (470.0, -470.0, 0.0), (470.0, 470.0, 0.0), (-470.0, 470.0, 0.0)]
    uvs = [(0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)]
    indices = [0, 1, 2, 0, 2, 3]

    body = b"VRTX" + struct.pack("<I", len(vertices)) + b"".join(struct.pack("<fff", *v) for v in vertices)
    body += b"PTYP" + struct.pack("<II", 1, 4)
    body += b"PCNT" + struct.pack("<II", 1, len(indices))
    body += b"PVTX" + struct.pack("<I", len(indices)) + b"".join(struct.pack("<H", i) for i in indices)
    body += b"MATS" + struct.pack("<II", 1, 0)
    body += struct.pack("<I", 0)  # material id
    body += b"UVAS" + struct.pack("<I", 1)
    body += b"UVBS" + struct.pack("<I", len(uvs)) + b"".join(struct.pack("<ff", *uv) for uv in uvs)
    geoset = struct.pack("<I", 4 + len(body)) + body
    geos = b"GEOS" + struct.pack("<I", len(geoset)) + geoset
    path.write_bytes(b"MDLX" + mtls + texs + geos)


def main() -> None:
    make_mdx(ROOT / "sample_basic.mdx", [(-100.0, -50.0, 0.0), (100.0, 50.0, 0.0)])
    make_mdx(ROOT / "sample_offset.mdx", [(200.0, 0.0, 0.0), (300.0, 0.0, 0.0)])
    (ROOT / "sample_empty.mdx").write_bytes(b"MDLX" + b"GEOS" + struct.pack("<I", 0))
    (ROOT / "sample_bad_magic.bin").write_bytes(b"not an mdx")
    make_circle_blp(ROOT / "war3mapImported" / "circle.blp")
    make_textured_quad_mdx(ROOT / "sample_circle_textured.mdx")
    make_textured_quad_mdx(ROOT / "sample_missing_texture.mdx", b"war3mapImported\\missing.blp")
    print(f"Generated test files in {ROOT}")


if __name__ == "__main__":
    main()
