$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
[xml]$manifest = (Get-Content (Join-Path $root 'uwp/Package.appxmanifest.in') -Raw).Replace('@GOPHER64_PACKAGE_VERSION@', '1.0.0.0')
$ns = [Xml.XmlNamespaceManager]::new($manifest.NameTable)
$ns.AddNamespace('appx', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10')
$ns.AddNamespace('rescap', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities')
$capability = $manifest.SelectNodes('/appx:Package/appx:Capabilities/rescap:Capability[@Name="codeGeneration"]', $ns)
if ($capability.Count -ne 1) { throw 'The packaged UWP manifest must declare codeGeneration exactly once.' }
$hostSource = Get-Content (Join-Path $root 'uwp/host/main.cpp') -Raw
if (-not $hostSource.Contains('jit-smoke.txt') -or -not $hostSource.Contains('jit-smoke: PASS (ret=142)')) {
    throw 'The host must expose the opt-in JIT smoke result in its log.'
}
Write-Host 'PASS: restricted codeGeneration capability and opt-in JIT smoke marker are present.'
