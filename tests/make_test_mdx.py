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


def main() -> None:
    make_mdx(ROOT / "sample_basic.mdx", [(-100.0, -50.0, 0.0), (100.0, 50.0, 0.0)])
    make_mdx(ROOT / "sample_offset.mdx", [(200.0, 0.0, 0.0), (300.0, 0.0, 0.0)])
    (ROOT / "sample_empty.mdx").write_bytes(b"MDLX" + b"GEOS" + struct.pack("<I", 0))
    (ROOT / "sample_bad_magic.bin").write_bytes(b"not an mdx")
    print(f"Generated test files in {ROOT}")


if __name__ == "__main__":
    main()
