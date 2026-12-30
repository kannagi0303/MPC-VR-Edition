# SPDX-License-Identifier: GPL-3.0-or-later
# Public ZIP only. Local dist may also contain research models and user profiles.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.IO.Compression
$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root 'dist'
$support = Join-Path $root 'VideoRenderer\build-support'
$output = Join-Path $dist 'MPC-VR-Edition.zip'
$temp = $output + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
. (Join-Path $PSScriptRoot 'bundle-notices.ps1')

function Get-BundleHash([IO.Stream]$Stream) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($Stream)) }
    finally { $sha.Dispose() }
}

function Assert-RegularPath([string]$Path) {
    if ((Get-Item -LiteralPath $Path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Refusing a redirected package path: $Path"
    }
}

$lock = [IO.File]::Open((Join-Path $root 'dist.package.lock'), 'OpenOrCreate', 'Write', 'None')
try {
    foreach ($sub in @('dist','dist\edition','dist\edition\sr','dist\edition\mfg','VideoRenderer\build-support\VRProfiles')) {
        Assert-RegularPath (Join-Path $root $sub)
    }
    if (Test-Path -LiteralPath $output) { Assert-RegularPath $output }
    $files = [ordered]@{}
    foreach ($name in @(
        'MPCControlCenter.exe','MPCVRMFG64.ax','MPCAR64.ax',
        'edition/sr/nvngx_dlss.dll','edition/mfg/nvngx_dlssg.dll',
        'edition/mfg/mpcvrmfg_nvngx.dll','edition/DirectML.dll',
        'edition/svdlut-fivek-srgb.dmlgraph','LICENSE.md'
    )) {
        $files[$name] = Join-Path $dist $name
    }
    $files['README.md'] = Join-Path $support 'README.dist.md'
    $version = & (Join-Path $PSScriptRoot 'edition-version.ps1')
    foreach ($name in @('MPCControlCenter.exe','MPCVRMFG64.ax','MPCAR64.ax')) {
        $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($files[$name])
        if ($info.ProductVersion -ne $version -or $info.FileVersion -ne $version) {
            throw "Version mismatch for $name. Rebuild all components for Edition $version."
        }
    }
    # Never distribute a local override from dist/VRProfiles.
    $profiles = @(Get-ChildItem -LiteralPath (Join-Path $support 'VRProfiles') -File -Filter '*.ini')
    if (!$profiles.Count) { throw 'Missing bundled VR projection profiles.' }
    foreach ($profile in $profiles) {
        $files['VRProfiles/' + $profile.Name] = $profile.FullName
    }
    Assert-RegularPath $files['LICENSE.md']
    Update-BundleNotices -Path $files['LICENSE.md']
    $hashes = @{}
    foreach ($file in $files.GetEnumerator()) {
        Assert-RegularPath $file.Value
        if ((Get-Item -LiteralPath $file.Value).Length -le 0) { throw "Empty input: $($file.Key)" }
        $stream = [IO.File]::OpenRead($file.Value)
        try { $hashes[$file.Key] = Get-BundleHash $stream }
        finally { $stream.Dispose() }
    }
    $zip = [IO.Compression.ZipFile]::Open($temp, 'Create')
    try {
        foreach ($file in $files.GetEnumerator()) {
            $null = [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $file.Value, $file.Key)
        }
    } finally { $zip.Dispose() }

    # Validate decompressed bytes before replacing a previous good archive.
    $zip = [IO.Compression.ZipFile]::OpenRead($temp)
    try {
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName
            $stream = $entry.Open()
            try { $hash = Get-BundleHash $stream }
            finally { $stream.Dispose() }
            if ($hash -ne $hashes[$name]) { throw "Unexpected or damaged entry: $name" }
            $hashes.Remove($name)
        }
        if ($hashes.Count) { throw "Missing entries: $($hashes.Keys -join ', ')" }
    } finally { $zip.Dispose() }
    if (Test-Path -LiteralPath $output) {
        [IO.File]::Replace($temp, $output, [System.Management.Automation.Language.NullString]::Value)
    } else {
        [IO.File]::Move($temp, $output)
    }
    Write-Host "[OK] Verified $($files.Count) files in $output"
} finally {
    $lock.Dispose()
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp -Force }
}
