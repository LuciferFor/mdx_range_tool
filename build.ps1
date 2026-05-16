param(
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root "build"

cmake -S $Root -B $BuildDir
if ($LASTEXITCODE -ne 0) {
    throw "CMake configure failed with exit code $LASTEXITCODE."
}

cmake --build $BuildDir --config $Configuration
if ($LASTEXITCODE -ne 0) {
    throw "CMake build failed with exit code $LASTEXITCODE."
}

$Candidates = @(
    (Join-Path $BuildDir "$Configuration\mdx-range.exe"),
    (Join-Path $BuildDir "mdx-range.exe")
)

foreach ($Candidate in $Candidates) {
    if (Test-Path $Candidate) {
        Copy-Item -LiteralPath $Candidate -Destination (Join-Path $Root "mdx-range.exe") -Force
        Write-Host "Built: $(Join-Path $Root 'mdx-range.exe')"
        exit 0
    }
}

throw "Build completed, but mdx-range.exe was not found in the expected CMake output paths."
