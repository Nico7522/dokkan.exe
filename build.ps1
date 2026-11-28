# Configure and build dokkan_loader with the CMake bundled in Visual Studio.
param([string]$Config = "Release")
$ErrorActionPreference = "Stop"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -property installationPath
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$major = (& $vswhere -latest -property installationVersion).Split('.')[0]
$gen = (& $cmake --help | Select-String "Visual Studio $major \d{4}" | Select-Object -First 1).Matches[0].Value
Set-Location $PSScriptRoot
if (-not (Test-Path build\CMakeCache.txt)) {
  & $cmake -S . -B build -G $gen -A x64
  if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
& $cmake --build build --config $Config --parallel
exit $LASTEXITCODE
