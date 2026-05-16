# mdx-range

`mdx-range.exe` reads Warcraft III binary `.mdx` files and estimates the model radius that best matches a JASS circular range such as `GroupEnumUnitsInRange`.

By default, the tool samples referenced BLP textures and ignores transparent or black pixels. This is useful for Warcraft ground decals where the mesh is a square plane but the visible effect is a circle.

The old geometry-only radius is still available with `--geometry-only`:

```text
geometryRadiusXY = max(sqrt(x*x + y*y))
```

Particle emitters, ribbons, animated texture effects, and animation-time deformation are not included in the visible-radius estimate.

## Build

Run from PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

This requires a C++17 compiler visible to CMake, such as Visual Studio Build Tools, MSVC, MinGW, or Clang.

## Usage

```powershell
.\mdx-range.exe "E:\path\model.mdx"
.\mdx-range.exe "E:\path\model.mdx" --scale 1.5
.\mdx-range.exe "E:\path\model.mdx" --json
.\mdx-range.exe "E:\path\model.mdx" --geometry-only
.\mdx-range.exe "E:\path\model.mdx" --alpha-threshold 32
.\mdx-range.exe "E:\path\model.mdx" --texture-root "E:\path\texture_root"
```

Important output fields:

- `suggestedJassRange`: the recommended JASS radius. In default mode this uses `visualRadiusXY`.
- `visualRadiusXY`: visible textured radius in Warcraft/JASS map units.
- `geometryRadiusXY`: raw mesh vertex radius.
- `geometrySuggestedRange`: geometry fallback radius after scale.
- `visualDiameterX`, `visualDiameterY`, `heightZ`: bounding-box helper values.
- `vertexCount`: number of vertices used in the calculation.
- `sampleCount`: number of visible texture samples used.
- `textureWarnings`: missing or unsupported textures. If no visible samples are found, the tool falls back to geometry.
