param(
    [ValidateSet("Release", "RelWithDebInfo", "Debug")]
    [string]$Config = "Release",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$RepoDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $RepoDir ("build-ninja-" + $Config.ToLower())

if (-not $env:DEV_DIR) {
    $env:DEV_DIR = "C:/Users/tokkime/tools"
}

# Locate MSVC x64 environment via vswhere
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) {
    throw "Visual Studio x64 C++ toolchain not found."
}
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"

# Ensure LLVM and sccache are on PATH
$extraPaths = @(
    "C:\Program Files\LLVM\bin",
    "C:\Strawberry\c\bin",
    "$env:LOCALAPPDATA\Microsoft\WinGet\Links",
    "$env:LOCALAPPDATA\Microsoft\WinGet\Packages"
)
$pathAdd = ($extraPaths | Where-Object { Test-Path $_ }) -join ";"

if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item $BuildDir -Recurse -Force
}

$sccacheBin = (Get-Command sccache -ErrorAction SilentlyContinue)
if (-not $sccacheBin) {
    $winGetSccache = "$env:LOCALAPPDATA\Microsoft\WinGet\Links\sccache.exe"
    if (Test-Path $winGetSccache) { $sccacheBin = $winGetSccache }
}
$launcherArg = if ($sccacheBin) { "-DCMAKE_CXX_COMPILER_LAUNCHER=`"$($sccacheBin -replace '\\','/')`"" } else { "" }

# Locate Windows SDK mt.exe
$sdkBin = (Get-ChildItem "C:\Program Files (x86)\Windows Kits\10\bin" -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -like "10.*" } | Sort-Object Name | Select-Object -Last 1).FullName
$mtArg = ""
if ($sdkBin) {
    $mtExe = Join-Path $sdkBin "x64\mt.exe"
    if (Test-Path $mtExe) { $mtArg = "-DCMAKE_MT=`"$($mtExe -replace '\\','/')`"" }
}

$cmd = "call `"$vcvars`" >nul && set `"PATH=%PATH%;$pathAdd`" && cmake -S `"$RepoDir\CppProject`" -B `"$BuildDir`" -G Ninja -DCMAKE_BUILD_TYPE=$Config -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_LINKER=lld-link $mtArg -DDEV_DIR=`"$env:DEV_DIR`" $launcherArg && cmake --build `"$BuildDir`" --parallel && cmake --install `"$BuildDir`""

& cmd.exe /d /c $cmd
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
