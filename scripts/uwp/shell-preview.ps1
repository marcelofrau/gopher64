# shell-preview.ps1 - render the P5 shell boot timeline to PNGs on the desktop, no console needed.
#
# Port-owned. Compiles uwp/shell/tests/shell_preview.cpp with clang-cl: the real shell code, with
# the few SDL calls it makes implemented in the test (PNG via Windows WIC) and ImGui
# draw data rasterised on the CPU on a simulated clock. Writes out/shell-preview/shell-*.png.
# A fake ROM library under out/shell-preview exercises the game grid. clang-cl must be on PATH.

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'common.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$sdlSrc = Join-Path (Split-Path $root -Parent) 'SDL3-uwp'
$imgui = Join-Path $root 'out/uwp-deps/imgui'
$out = Join-Path $root 'out/shell-preview'
if (-not (Test-Path (Join-Path $imgui 'imgui.h'))) { throw 'ImGui missing: run scripts/uwp/prepare-host.ps1 (or build-host.ps1) once.' }

# MSVC/SDK environment matching the active Visual Studio installation.
$vs = Get-UwpVisualStudio
$vcvars = Join-Path $vs.Install 'VC/Auxiliary/Build/vcvars64.bat'
cmd /c "`"$vcvars`" >nul 2>nul && set" | ForEach-Object {
    if ($_ -match '^(INCLUDE|LIB|LIBPATH|PATH)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
}
$cc = if (Get-Command cl -ErrorAction SilentlyContinue) { 'cl' } elseif (Get-Command clang-cl -ErrorAction SilentlyContinue) { 'clang-cl' } else { throw 'Neither cl nor clang-cl found on PATH.' }

New-Item -ItemType Directory -Force -Path $out, "$out/obj" | Out-Null
$exe = Join-Path $out 'shell_preview.exe'
$sources = @('uwp/shell/tests/shell_preview.cpp', 'uwp/shell/shell.cpp', 'uwp/shell/netplay_page.cpp', 'uwp/shell/library.cpp', 'uwp/shell/metadata.cpp', 'uwp/shell/ra.cpp', 'uwp/shell/sfx.cpp', 'uwp/shell/logo3d.cpp',
    'out/uwp-deps/imgui/imgui.cpp', 'out/uwp-deps/imgui/imgui_draw.cpp', 'out/uwp-deps/imgui/imgui_tables.cpp',
    'out/uwp-deps/imgui/imgui_widgets.cpp') |
    ForEach-Object { Join-Path $root $_ }
& $cc /nologo /std:c++17 /EHsc /O2 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DUNICODE /D_UNICODE /DG64_SHELL_NO_HTTP /DG64_SHELL_NO_AUDIO /DG64_RA_NO_RUST_ABI `
    /I (Join-Path $sdlSrc 'include') /I $imgui `
    @sources "/Fo$out/obj/" "/Fe$exe" /link windowsapp.lib windowscodecs.lib ole32.lib
if ($LASTEXITCODE) { throw 'shell_preview build failed.' }

$metaExe = Join-Path $out 'metadata_test.exe'
$metaSources = @('uwp/shell/tests/metadata_test.cpp', 'uwp/shell/library.cpp', 'uwp/shell/metadata.cpp', 'uwp/shell/sfx.cpp') |
    ForEach-Object { Join-Path $root $_ }
& $cc /nologo /std:c++17 /EHsc /O2 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DUNICODE /D_UNICODE /DG64_SHELL_NO_HTTP /DG64_SHELL_NO_AUDIO `
    /I (Join-Path $sdlSrc 'include') /I $imgui `
    @metaSources "/Fo$out/obj/" "/Fe$metaExe" /link windowsapp.lib windowscodecs.lib ole32.lib
if ($LASTEXITCODE) { throw 'metadata_test build failed.' }
& $metaExe
if ($LASTEXITCODE) { throw "metadata_test failed ($LASTEXITCODE)." }

$raExe = Join-Path $out 'ra_test.exe'
$raSources = @('uwp/shell/tests/ra_test.cpp', 'uwp/shell/ra.cpp', 'uwp/shell/library.cpp', 'uwp/shell/metadata.cpp') |
    ForEach-Object { Join-Path $root $_ }
& $cc /nologo /std:c++17 /EHsc /O2 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DUNICODE /D_UNICODE /DG64_SHELL_NO_HTTP /DG64_RA_NO_RUST_ABI `
    /I (Join-Path $sdlSrc 'include') /I $imgui `
    @raSources "/Fo$out/obj/" "/Fe$raExe" /link windowsapp.lib windowscodecs.lib ole32.lib
if ($LASTEXITCODE) { throw 'ra_test build failed.' }
& $raExe
if ($LASTEXITCODE) { throw "ra_test failed ($LASTEXITCODE)." }

# Stand-in packaged assets (the vcxproj links docs/assets into shell\) and a fake ROM library.
$assets = Join-Path $out 'assets'
New-Item -ItemType Directory -Force -Path "$assets/fonts" | Out-Null
Copy-Item (Join-Path $root 'docs/assets/exported/*') $assets -Recurse -Force
Copy-Item (Join-Path $root 'docs/assets/fonts/ChiKareGo2.ttf') "$assets/fonts" -Force
Copy-Item (Join-Path $root 'docs/assets/fonts/contm.ttf') "$assets/fonts" -Force
New-Item -ItemType Directory -Force -Path "$assets/browser" | Out-Null
Copy-Item (Join-Path $root 'docs/assets/tela/*.png') "$assets/browser" -Force
$local = Join-Path $out 'local'
$roms = Join-Path $out 'roms'
New-Item -ItemType Directory -Force -Path $local, $roms | Out-Null
foreach ($name in 'Alpha Racer', 'Blue Planet Odyssey', 'Castle Quest 64', 'Dino Valley', 'Echo Kart', 'Frost Pilot',
    'Gopher Party', 'Harbor Rescue', 'Island Golf', 'Jungle Drums', 'Kite Rally', 'Lunar Base 64', 'Mole Patrol') {
    Set-Content -LiteralPath (Join-Path $roms "$name.z64") -Value 'placeholder' -Encoding ascii
}
Set-Content -LiteralPath (Join-Path $local 'shell-library.txt') -Value $roms -Encoding utf8NoBOM

Get-ChildItem $out -File | Where-Object Name -Match '^(shell|pause)-.*\.(bmp|png)$' | Remove-Item -Force
& $exe $out $assets $local
if ($LASTEXITCODE) { throw "shell_preview failed ($LASTEXITCODE)." }

$pauseExe = Join-Path $out 'pause_menu_test.exe'
$pauseSources = @('uwp/shell/tests/pause_menu_test.cpp', 'uwp/shell/pause_menu.cpp', 'out/uwp-deps/imgui/imgui.cpp',
    'out/uwp-deps/imgui/imgui_draw.cpp', 'out/uwp-deps/imgui/imgui_tables.cpp', 'out/uwp-deps/imgui/imgui_widgets.cpp') |
    ForEach-Object { Join-Path $root $_ }
& $cc /nologo /std:c++17 /EHsc /O2 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /DUNICODE /D_UNICODE /I $imgui `
    @pauseSources "/Fo$out/obj/" "/Fe$pauseExe"
if ($LASTEXITCODE) { throw 'pause_menu_test build failed.' }
& $pauseExe $out $assets
if ($LASTEXITCODE) { throw "pause_menu_test failed ($LASTEXITCODE)." }

Add-Type -AssemblyName System.Drawing
Get-ChildItem $out -Filter '*.bmp' | ForEach-Object {
    $image = [Drawing.Image]::FromFile($_.FullName)
    $image.Save([IO.Path]::ChangeExtension($_.FullName, '.png'), [Drawing.Imaging.ImageFormat]::Png)
    $image.Dispose()
    Remove-Item $_.FullName
}
Get-ChildItem $out -File | Where-Object Name -Match '^(shell|pause)-.*\.png$' | ForEach-Object { Write-Host $_.FullName }
