# ============================================================
#  build-installer.ps1 - build the one standard Windows installer
#  - always writes to build\AI Usage Counter.msi, replacing the last one
#  - copies it to the Desktop and Z: folders when they exist
#  - version comes from windows\package.json (the only place to bump it)
# ============================================================
$ErrorActionPreference = "Stop"
$Root    = Split-Path $PSScriptRoot -Parent
$AppDir  = Join-Path $Root "windows"
$OutDir  = Join-Path $Root "build"
$OutName = "AI Usage Counter.msi"
$CopyTo  = @(
    (Join-Path ([Environment]::GetFolderPath("Desktop")) "AI Usage Counter build"),
    "Z:\Program\AI Usage Counter build"
)

$version = (Get-Content (Join-Path $AppDir "package.json") -Raw | ConvertFrom-Json).version
Write-Host "Building AI Usage Counter $version" -ForegroundColor Cyan

# Rust needs the MSVC environment; load it unless this shell already has it.
$vcvars = ""
if (-not $env:VCINSTALLDIR) {
    $found = Get-ChildItem "C:\Program Files*\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvarsall.bat" |
        Select-Object -First 1
    if (-not $found) { throw "vcvarsall.bat not found - install the MSVC Build Tools (windows\install.ps1)" }
    $vcvars = "call `"$($found.FullName)`" x64 10.0.26100.0 >nul"
}
$bat = Join-Path $env:TEMP "ai-usage-build.bat"
@"
@echo off
$vcvars
set "PATH=%USERPROFILE%\.cargo\bin;%PATH%"
cd /d "$AppDir"
if not exist node_modules call npm ci || exit /b 1
call npm run tauri build -- --bundles msi
"@ | Set-Content $bat -Encoding Ascii
cmd /c $bat
$code = $LASTEXITCODE
Remove-Item $bat
if ($code -ne 0) { throw "build failed (exit $code)" }

$msi = Join-Path $AppDir "src-tauri\target\release\bundle\msi\AI Usage Counter_${version}_x64_en-US.msi"
New-Item -ItemType Directory -Force $OutDir | Out-Null
Copy-Item $msi (Join-Path $OutDir $OutName) -Force
Write-Host "OK  $OutDir\$OutName  ($version)" -ForegroundColor Green

foreach ($dir in $CopyTo) {
    if (Test-Path $dir) {
        Copy-Item $msi (Join-Path $dir $OutName) -Force
        Write-Host "OK  $dir\$OutName" -ForegroundColor Green
    } else {
        Write-Host "--  $dir not available, skipped" -ForegroundColor Yellow
    }
}
