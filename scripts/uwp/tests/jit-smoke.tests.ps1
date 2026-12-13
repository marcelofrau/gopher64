$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
[xml]$manifest = (Get-Content (Join-Path $root 'uwp/Package.appxmanifest.in') -Raw).Replace('@GOPHER64_PACKAGE_VERSION@', '1.0.0.0')
$ns = [Xml.XmlNamespaceManager]::new($manifest.NameTable)
$ns.AddNamespace('appx', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10')
$ns.AddNamespace('rescap', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities')
$capability = $manifest.SelectNodes('/appx:Package/appx:Capabilities/rescap:Capability[@Name="codeGeneration"]', $ns)
if ($capability.Count -ne 1) { throw 'The packaged UWP manifest must declare codeGeneration exactly once.' }
$hostSource = Get-Content (Join-Path $root 'uwp/host/main.cpp') -Raw
if (-not $hostSource.Contains('run_jit_smoke()') -or
    -not $hostSource.Contains('jit-smoke: PASS (ret=142)')) {
    throw 'The host must expose the JIT smoke result in its log.'
}
if ($hostSource.Contains('jit-smoke.txt')) {
    throw 'The host must run the JIT smoke without a LocalState marker.'
}
$serverSource = Get-Content (Join-Path $root 'uwp/host/probe_server.cpp') -Raw
if ($serverSource.Contains('/markers/jit-smoke') -or $serverSource.Contains('jit-smoke.txt')) {
    throw 'The diagnostic probe must not manage a JIT smoke marker.'
}
$clientSource = Get-Content (Join-Path $root 'scripts/uwp/probe.ps1') -Raw
if ($clientSource.Contains("'markers'") -or $clientSource.Contains("'marker-add'") -or
    $clientSource.Contains("'marker-remove'") -or $clientSource.Contains('X-G64-Diagnostic-Marker')) {
    throw 'The probe CLI must not expose JIT marker operations.'
}
Write-Host 'PASS: restricted codeGeneration capability and automatic JIT smoke are present.'
