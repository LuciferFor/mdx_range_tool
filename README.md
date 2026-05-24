# mdx-range

`mdx-range.exe` reads Warcraft III binary `.mdx` files and estimates the model radius that best matches a JASS circular range such as `GroupEnumUnitsInRange`.

By default, the tool samples referenced BLP textures and ignores transparent or black pixels. It also estimates PRE2 ParticleEmitter2 bounds from emitter footprint, billboard scaling, speed, latitude, and lifespan. This is useful for Warcraft effects where the mesh is tiny but the visible particles cover a much larger area.

The old geometry-only radius is still available with `--geometry-only`:

```text
geometryRadiusXY = max(sqrt(x*x + y*y))
```

ParticleEmitter2 (`PRE2`) emitters are included as a conservative estimate, not a full Warcraft renderer simulation. Ribbons, older particle emitters, animated texture effects, and animation-time mesh deformation are not included in the visible-radius estimate.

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
- `particleRadiusXY`: estimated radius contributed by PRE2 ParticleEmitter2 systems.
- `geometryRadiusXY`: raw mesh vertex radius.
- `geometrySuggestedRange`: geometry fallback radius after scale.
- `visualDiameterX`, `visualDiameterY`, `heightZ`: bounding-box helper values.
- `vertexCount`: number of vertices used in the calculation.
- `sampleCount`: number of visible texture samples used.
- `particleEmitter2Count`, `particleEmitter2EstimatedCount`: total PRE2 emitters found and emitters that contributed to the estimate.
- `textureWarnings`: missing or unsupported textures. If no visible samples are found, the tool falls back to geometry.
