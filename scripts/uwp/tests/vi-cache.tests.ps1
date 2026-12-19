param([string]$Driver)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../../..").Path
$rdp = Join-Path $root 'parallel-rdp/parallel-rdp-standalone'
$lib = Get-ChildItem "$root/target/x86_64-uwp-windows-msvc/release/build" -Recurse -Filter parallel-rdp.lib |
    Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
if (!$lib) { throw 'Build UWP Release before running this test.' }
$tmp = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) (New-Guid).Guid)
try {
    $cc = Get-Command clang-cl -All | Sort-Object {
        [version]($_.FileVersionInfo.ProductVersion -replace '[^\d.].*$')
    } -Descending | Select-Object -First 1
    & $cc.Source /nologo /std:c++20 /MD /O2 /EHsc /DNDEBUG /DVK_USE_PLATFORM_WIN32_KHR -march=x86-64-v3 `
        "/I$rdp/vulkan-headers/include" "/I$rdp/volk" "/I$rdp/parallel-rdp" "/I$rdp/vulkan" "/I$rdp/util" `
        "/Fo$tmp/vi.obj" "/Fe$tmp/vi.exe" "$root/uwp/compat/tests/vi_cache_test.cpp" /link /STACK:8388608 `
        $lib.FullName "$($lib.DirectoryName)/volk.lib" windowsapp.lib
    if ($LASTEXITCODE) { throw 'VI cache test compilation failed.' }
    $crt = Get-AppxPackage -Name Microsoft.VCLibs.140.00 | Where-Object Architecture -eq X64 |
        Sort-Object Version -Descending | Select-Object -First 1
    if (!$crt) { throw 'Install x64 Microsoft.VCLibs.140.00 to load the Dozen UWP DLL.' }
    if (!$Driver) { $Driver = Join-Path $root 'out/uwp-dozen/vulkan_dzn.dll' }
    & "$tmp/vi.exe" (Resolve-Path -LiteralPath $Driver).Path $crt.InstallLocation
    if ($LASTEXITCODE) { throw "VI cache test failed: $LASTEXITCODE" }
    Write-Host 'PASS: VI reuse, RDP fills and NumWorkGroups matched, including RDP replay with a reloaded pipeline cache.'
} finally {
    Remove-Item -LiteralPath $tmp.FullName -Recurse -Force
}
