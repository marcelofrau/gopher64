$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../../..").Path
$rdp = Join-Path $root 'parallel-rdp/parallel-rdp-standalone'
$tmp = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) (New-Guid).Guid)
try {
    $cc = Get-Command clang-cl -All | Sort-Object {
        [version]($_.FileVersionInfo.ProductVersion -replace '[^\d.].*$')
    } -Descending | Select-Object -First 1
    $flags = @('/nologo', '/O2', '-mtune=znver2', "/I$rdp/vulkan-headers/include", "/I$rdp/volk")
    & $cc.Source @flags /c "/Fo$tmp/volk.obj" "$rdp/volk/volk.c"
    if ($LASTEXITCODE) { throw 'Volk compilation failed.' }
    foreach ($test in 'dozen_timing', 'rdp_batch') {
        & $cc.Source @flags /std:c++20 /EHsc "/Fo$tmp/$test.obj" "/Fe$tmp/$test.exe" `
            "$root/uwp/compat/tests/${test}_test.cpp" /link "$tmp/volk.obj"
        if ($LASTEXITCODE) { throw "$test compilation failed." }
        & "$tmp/$test.exe"
        if ($LASTEXITCODE) { throw "$test failed." }
        Write-Host "PASS: $test"
    }
} finally {
    Remove-Item -LiteralPath $tmp.FullName -Recurse -Force
}
