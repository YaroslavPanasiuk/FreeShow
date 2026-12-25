# Builds the engine and runs its tests. Usage: ./build.ps1 [-NoTest] [-Only <test name>]
param([switch]$NoTest, [string]$Only = "")
$ErrorActionPreference = "Stop"
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
if (-not $vs) { throw "Visual Studio Build Tools not found" }
$bat = "$vs\VC\Auxiliary\Build\vcvars64.bat"
$cm = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake"
$env:PATH = "$cm\CMake\bin;$cm\Ninja;$env:PATH"
cmd /c "`"$bat`" >nul && set" | ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] } }
$env:PATH = "$cm\CMake\bin;$cm\Ninja;$env:PATH"
cmake -S $PSScriptRoot -B "$PSScriptRoot\build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo | Select-Object -Last 3
if ($LASTEXITCODE) { exit 1 }
cmake --build "$PSScriptRoot\build"
if ($LASTEXITCODE) { exit 1 }
cmake --install "$PSScriptRoot\build" --prefix "$PSScriptRoot\build\package" | Out-Null
if ($LASTEXITCODE) { exit 1 }
if (-not $NoTest) { ctest --test-dir "$PSScriptRoot\build" --output-on-failure -j 2 $(if ($Only) { "-R", $Only }); exit $LASTEXITCODE }
