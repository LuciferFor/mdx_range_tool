# mdx-range

`mdx-range.exe` reads Warcraft III binary `.mdx` mesh vertices and estimates the model radius that best matches a JASS circular range such as `GroupEnumUnitsInRange`.

The measured radius is the maximum horizontal distance from the model origin to any `GEOS/VRTX` vertex:

```text
radiusXY = max(sqrt(x*x + y*y))
```

This is intentionally geometry-only. Particle emitters, ribbons, animated texture effects, and animation-time deformation are not included.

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
```

Important output fields:

- `radiusXY`: default-scale geometry radius in Warcraft/JASS map units.
- `scaledRadiusXY`: `radiusXY * --scale`.
- `suggestedJassRange`: `ceil(scaledRadiusXY)`.
- `diameterX`, `diameterY`, `heightZ`: bounding-box helper values.
- `vertexCount`: number of vertices used in the calculation.
