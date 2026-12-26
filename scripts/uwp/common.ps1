function Test-UwpDebugCrtImport([string]$Module) {
    return $Module -match '^(vccorlib|msvcp|vcruntime|concrt|vcomp)[0-9_]*d(_app)?\.dll$|^ucrtbased\.dll$'
}

function Test-UwpAllowedAdvapiImports([string[]]$Lines) {
    $inside = $false
    $symbols = @()
    foreach ($line in $Lines) {
        if ($line -match '^\s{4}([A-Za-z0-9_.-]+\.dll)\s*$') {
            $inside = $Matches[1] -ieq 'advapi32.dll'
        } elseif ($line -match '^\s*Summary\s*$') {
            $inside = $false
        } elseif ($inside -and $line -match '^\s*Ordinal\s+\d+\s*$') {
            return $false
        } elseif ($inside -and $line -match '^\s+[0-9A-Fa-f]+\s+(\S+)\s*$') {
            $symbols += $Matches[1]
        }
    }
    if ($symbols.Count -eq 0) { return $false }
    foreach ($symbol in $symbols) {
        if ($symbol -cnotin @('EventRegister', 'EventUnregister', 'EventWriteTransfer')) { return $false }
    }
    return $true
}

function Resolve-UwpPhysicalPath([string]$Path, [int]$Depth = 0) {
    if ($Depth -gt 32) { throw "Too many links while resolving $Path" }
    if (-not [IO.Path]::IsPathRooted($Path)) { $Path = Join-Path (Get-Location).Path $Path }
    $path = [IO.Path]::GetFullPath($Path)
    $current = [IO.Path]::GetPathRoot($path)
    foreach ($part in $path.Substring($current.Length).Split([IO.Path]::DirectorySeparatorChar, [StringSplitOptions]::RemoveEmptyEntries)) {
        $next = Join-Path $current $part
        $item = Get-Item -LiteralPath $next -Force -ErrorAction SilentlyContinue
        if ($item -and $item.LinkType) {
            $target = $item.Target
            if (-not $target) { throw "Cannot resolve link: $next" }
            if (-not [IO.Path]::IsPathRooted($target)) { $target = Join-Path (Split-Path -Parent $next) $target }
            $current = Resolve-UwpPhysicalPath $target ($Depth + 1)
        } else {
            $current = $next
        }
    }
    return $current
}

function Get-UwpCargoLibraryPath([string]$LibraryPath) {
    $paths = $LibraryPath.Split(';') | ForEach-Object {
        if ($_ -match '(?i)[\\/]lib[\\/]x64[\\/]store[\\/]?$') { $_ -replace '(?i)[\\/]store[\\/]?$', '' }
        else { $_ }
    }
    return ($paths -join ';')
}

function Get-UwpHostBuildDir([string]$Root, [string]$Version) {
    return Resolve-UwpPhysicalPath $Root
}

function Get-UwpHostOutputDir([string]$Root, [string]$Version) {
    $output = Resolve-UwpPhysicalPath (Join-Path $Root 'out/uwp-host')
    foreach ($part in @('Debug', 'Release', 'Debug/AppX', 'Release/AppX')) {
        $path = Join-Path $output $part
        if ((Resolve-UwpPhysicalPath $path) -ne $path) { throw "AppX output subdirectory must not be a junction: $path" }
    }
    return $output
}

# Upstream version from Cargo.toml plus a build number that grows on every build of this checkout.
function New-UwpPackageVersion([string]$Root, [string]$Output) {
    $cargo = Get-Content -LiteralPath (Join-Path $Root 'Cargo.toml') -Raw
    if ($cargo -notmatch '(?ms)^\[package\][^\[]*?^version\s*=\s*"(\d+\.\d+\.\d+)') { throw 'Cargo.toml has no package version.' }
    $upstream = $Matches[1]
    New-Item -ItemType Directory -Path $Output -Force | Out-Null
    # Exclusive access: two builds must not take the same number.
    $stream = [IO.File]::Open((Join-Path $Output 'build-number.txt'), 'OpenOrCreate', 'ReadWrite', 'None')
    try {
        $text = [IO.StreamReader]::new($stream).ReadToEnd().Trim()
        $last = 0
        if ($text -and -not [int]::TryParse($text, [ref]$last)) { throw "Invalid build number: $text" }
        # Recover from a lost counter using the packages still on disk.
        foreach ($package in Get-ChildItem -LiteralPath (Join-Path $Output 'AppPackages') -Directory -ErrorAction SilentlyContinue) {
            if ($package.Name -match '^gopher64-uwp_[1-9]\d*\.\d+\.\d+\.(\d+)_x64') { $last = [math]::Max($last, [int]$Matches[1]) }
        }
        $next = $last + 1
        if ($next -gt 65535) { throw 'The UWP build number exceeded 65535.' }
        $bytes = [Text.Encoding]::ASCII.GetBytes("$next")
        $stream.SetLength(0)
        $stream.Write($bytes, 0, $bytes.Length)
    } finally { $stream.Dispose() }
    return "$upstream.$next"
}

# Keeps the newest packages of one configuration and deletes the older ones.
function Remove-OldUwpPackages([string]$PackageDir, [string]$Configuration, [int]$Keep = 3) {
    $suffix = if ($Configuration -eq 'Debug') { '_Debug' } else { '' }
    $old = @(Get-ChildItem -LiteralPath $PackageDir -Directory |
        Where-Object { $_.Name -match "^gopher64-uwp_\d+\.\d+\.\d+\.\d+_x64${suffix}_Test$" -and -not $_.LinkType } |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -Skip $Keep)
    foreach ($package in $old) {
        try { Remove-Item -LiteralPath $package.FullName -Recurse -Force -ErrorAction Stop }
        catch { Write-Warning "Could not delete old package $($package.Name): $($_.Exception.Message)" }
    }
    if ($old.Count) { Write-Host "Old $Configuration packages cleaned up: $($old.Count) (keeping $Keep)." }
}

# Each import audit extracts the packaged modules into its own GUID directory.
function Remove-OldUwpAudits([string]$AuditDir, [int]$Keep = 3) {
    $old = @(Get-ChildItem -LiteralPath $AuditDir -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^[0-9a-f]{32}$' -and -not $_.LinkType } |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -Skip $Keep)
    foreach ($audit in $old) {
        try { Remove-Item -LiteralPath $audit.FullName -Recurse -Force -ErrorAction Stop }
        catch { Write-Warning "Could not delete old audit $($audit.Name): $($_.Exception.Message)" }
    }
}

function Assert-UwpRuntimeFiles($Zip) {
    foreach ($name in @('gopher64-uwp.exe', 'SDL3.dll', 'SDL3_ttf.dll', 'vulkan_dzn.dll', 'dxil.dll')) {
        if (-not $Zip.GetEntry($name)) { throw "Package is missing $name" }
    }
}

function Get-UwpDozenDir([string]$Root, [string]$BuildDir, [string]$Explicit) {
    if ($Explicit) { return $Explicit }
    $preferred = Join-Path (Split-Path -Parent $BuildDir) 'uwp-dozen'
    if (Test-Path -LiteralPath $preferred -PathType Container) {
        $files = @(@('vulkan_dzn.dll', 'dxil.dll') | Where-Object { -not (Test-Path -LiteralPath (Join-Path $preferred $_) -PathType Leaf) })
        if ($files.Count -eq 0) { return $preferred }
        Write-Warning "Local Dozen pair is incomplete: $($files -join ', '). Trying the legacy source."
    }
    $legacy = Join-Path $Root '../scummvm-uwp/extern/retroarch/pkg/msvc-uwp/RetroArch-msvcUWP/MESA/x64'
    if (Test-Path -LiteralPath $legacy -PathType Container) {
        foreach ($name in @('vulkan_dzn.dll', 'dxil.dll')) {
            if (-not (Test-Path -LiteralPath (Join-Path $legacy $name) -PathType Leaf)) {
                throw "Legacy Dozen directory is missing $name."
            }
        }
        return $legacy
    }
    return ''
}

function Get-UwpVisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; install Visual Studio with the UWP C++ tools.' }
    $cmakeHelp = (& cmake --help) -join "`n"
    foreach ($candidate in @(
        @{ Generator = 'Visual Studio 18 2026'; Version = '2026'; Range = '[18.0,19.0)' },
        @{ Generator = 'Visual Studio 17 2022'; Version = '2022'; Range = '[17.0,18.0)' }
    )) {
        if ($cmakeHelp -notmatch [regex]::Escape($candidate.Generator)) { continue }
        # Full VS registers ComponentGroup.UWP.VC; Build Tools registers ComponentGroup.UWP.VC.BuildTools.
        $install = foreach ($uwpGroup in 'Microsoft.VisualStudio.ComponentGroup.UWP.VC', 'Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools') {
            & $vswhere -products * -version $candidate.Range `
                -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 $uwpGroup `
                -property installationPath
        }
        $install = $install | Select-Object -First 1
        if ($install) {
            return [pscustomobject]@{ Generator = $candidate.Generator; Version = $candidate.Version; Install = $install }
        }
    }
    throw 'No supported Visual Studio install with the UWP C++ tools and CMake generator was found.'
}

function Read-UwpLog([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    $reader = [IO.StreamReader]::new($stream)
    try { while ($null -ne ($line = $reader.ReadLine())) { $line } }
    finally { $reader.Dispose() }
}

function Get-UwpPackage([string]$Path) {
    $item = Get-Item -LiteralPath $Path
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($item.FullName)
    try {
        foreach ($name in 'AppxManifest.xml', 'gopher64-uwp.exe', 'SDL3.dll', 'SDL3_ttf.dll') {
            if (-not $zip.GetEntry($name)) { throw "Package missing $name" }
        }
        $reader = [IO.StreamReader]::new($zip.GetEntry('AppxManifest.xml').Open())
        try { [xml]$manifest = $reader.ReadToEnd() } finally { $reader.Dispose() }
        if ($manifest.Package.Identity.Name -ne 'Gopher64.UWP.Dev' -or $manifest.Package.Identity.ProcessorArchitecture -ne 'x64') {
            throw 'Package is not the Gopher64 x64 development app.'
        }
        $dependencyDir = Join-Path $item.DirectoryName 'Dependencies/x64'
        $dependencies = @(Get-ChildItem -LiteralPath $dependencyDir -Filter 'Microsoft.VCLibs*.appx' -File -ErrorAction SilentlyContinue)
        if ($dependencies.Count -eq 0) { throw "No x64 VCLibs dependency in $dependencyDir" }
        return [pscustomobject]@{ File = $item; Version = $manifest.Package.Identity.Version; Dependencies = $dependencies }
    } finally { $zip.Dispose() }
}
