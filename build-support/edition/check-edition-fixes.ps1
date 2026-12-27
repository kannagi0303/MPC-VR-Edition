# SPDX-License-Identifier: GPL-3.0-or-later
# Offline build guard. No Git checkout, upstream tree or private notes required.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
function Read-Manifest([string]$name) {
    Get-Content -LiteralPath (Join-Path $PSScriptRoot "$name.json") -Raw -Encoding UTF8 | ConvertFrom-Json
}

# Fix-only files must round trip to the exact upstream blob after CRLF normalization.
function Get-LfBlob([string]$text) {
    $bytes = [Text.Encoding]::UTF8.GetBytes($text.Replace("`r`n", "`n"))
    $prefix = [Text.Encoding]::ASCII.GetBytes("blob $($bytes.Length)" + [char]0)
    $sha = [Security.Cryptography.SHA1]::Create()
    try {
        $null = $sha.TransformBlock($prefix, 0, $prefix.Length, $prefix, 0)
        return [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-', '').ToLowerInvariant()
    } finally { $sha.Dispose() }
}

$baseline = (Read-Manifest 'upstream-baseline').commit
$registry = Read-Manifest 'fixes'
if ($registry.schemaVersion -ne 1 -or $registry.fixes -isnot [array] -or $baseline -cnotmatch '^[a-f0-9]{40}$') {
    throw 'Invalid Edition fixes manifest or upstream baseline.'
}
$native = @{}
$contracts = @{}
foreach ($prefix in @('upstream-', 'upstream-integration-')) {
    $files = Read-Manifest "${prefix}files"
    $boundary = Read-Manifest "${prefix}boundary"
    if ($files.commit -ne $baseline -or $boundary.commit -ne $baseline) { throw 'Stale upstream manifests.' }
    $paths = @{}
    foreach ($file in $files.files) {
        $path = if ($file.localPath) { $file.localPath } else { $file.path }
        $paths[$file.path] = $path
        $native[$path] = $file.gitBlob
    }
    foreach ($entry in $boundary.files) {
        foreach ($id in $entry.fixIds) {
            $key = "$id|$($paths[$entry.path])"
            if (!$id -or !$paths[$entry.path] -or $contracts.ContainsKey($key)) { throw "Invalid fix boundary $key" }
            $contracts[$key] = $true
        }
    }
}

$ids = @{}
$behaviors = @{}
$pending = @{}
$restore = @{}
$owners = @{}
foreach ($fix in $registry.fixes) {
    $id = $fix.id
    if ($id -cnotmatch '^VRF-[a-z0-9]+(-[a-z0-9]+)*$' -or $ids.ContainsKey($id)) { throw "Invalid or duplicate ID $id" }
    if (!$fix.behavior -or $behaviors.ContainsKey($fix.behavior)) { throw "Missing or duplicate behavior for $id" }
    $behaviors[$fix.behavior] = $id
    $ids[$id] = $true
    if ($fix.reviewedUpstream -cne $baseline) { throw "Review $id against $baseline before building." }
    if (!$fix.sources -or !$fix.checks -or !$fix.sites) { throw "Incomplete provenance or sites for $id" }
    foreach ($url in $fix.sources) {
        if ($url -cnotmatch '^https://[^/]+/.+/commit/[a-f0-9]{40}$') { throw "Unpinned source for $id" }
    }
    foreach ($site in $fix.sites) {
        $path = $site.path
        $key = "$id|$path"
        if (!$path -or !$site.lines -or $pending.ContainsKey($key)) { throw "Missing or duplicate site $key" }
        if ($native.ContainsKey($path)) {
            if (!$contracts.ContainsKey($key)) { throw "Missing native boundary for $key" }
            $contracts.Remove($key)
        } elseif ($site.restoreBlob) { throw "No upstream file for $key" }
        if ($owners.ContainsKey($path)) {
            if ($restore[$path] -ne $site.restoreBlob) { throw "Conflicting restoration policies for $path" }
            Write-Warning "Review overlapping fixes in $path ($($owners[$path]), $id)"
        }
        $owners[$path] = $id
        $restore[$path] = $site.restoreBlob
        $pending[$key] = @{}
        foreach ($line in $site.lines) {
            if (!$line.after -or $pending[$key].ContainsKey($line.after) -or
                ($line.inserted -and $null -ne $line.before) -or
                ($site.restoreBlob -and !$line.inserted -and (!$line.before -or $line.before -ceq $line.after))) {
                throw "Invalid or duplicate change for $key"
            }
            # Repeated hooks must match the exact reviewed count.
            $copies = if ($null -eq $line.occurrences) { 1 } else { $line.occurrences }
            if (($copies -isnot [int] -and $copies -isnot [long]) -or $copies -lt 1 -or ($site.restoreBlob -and !$line.inserted -and $copies -ne 1)) {
                throw "Invalid occurrence count for $key"
            }
            $pending[$key][$line.after] = @{ before = $line.before; inserted = $line.inserted; remaining = $copies }
        }
    }
}
if ($contracts.Count) { throw "Orphan fix boundaries: $($contracts.Keys -join ', ')" }
foreach ($fix in $registry.fixes) {
    foreach ($dep in $fix.requires) {
        if (!$ids.ContainsKey($dep) -or $dep -eq $fix.id) { throw "Invalid dependency $dep for $($fix.id)" }
    }
}

# Scan even with an empty registry so retirement cannot leave stale markers.
$dirs = 'Source','Include','Shaders','build-support' | ForEach-Object { Join-Path $root $_ }
$files = Get-ChildItem -LiteralPath $dirs -Recurse -File |
    Where-Object { $_.Extension -match '^\.(c|cc|cpp|h|hpp|inc|inl|hlsl|hlsli|rc2?|targets|props|vcxproj)$' }
foreach ($file in $files) {
    $path = $file.FullName.Substring($root.Length + 1).Replace('\','/')
    $text = [IO.File]::ReadAllText($file.FullName)
    if ($path -like 'Source/Edition/Fixes/*' -and !$owners.ContainsKey($path)) { throw "Unregistered fix file $path" }
    if (!$text.Contains('[VRF-')) { continue }
    $text = $text.Replace("`r`n", "`n")
    # Restore whole lines. A nested hook can end in the complete text of a less indented hook.
    $original = [Collections.Generic.List[string]]::new()
    foreach ($line in $text.Split("`n")) {
        if (!$line.Contains('[VRF-')) {
            if ($restore[$path]) { $original.Add($line) }
            continue
        }
        if ($line.TrimEnd("`r") -cnotmatch '^(.+) // \[(VRF-[a-z0-9-]+)\]$') { throw "Malformed marker in $path" }
        $after = $Matches[1]
        $key = "$($Matches[2])|$path"
        if (!$pending.ContainsKey($key) -or !$pending[$key].ContainsKey($after) -or
            $pending[$key].Keys -cnotcontains $after) { throw "Unexpected or repeated fix in $key" }
        $change = $pending[$key][$after]
        if ($restore[$path] -and !$change.inserted) { $original.Add($change.before) }
        $change.remaining--
        if (!$change.remaining) { $pending[$key].Remove($after) }
        if (!$pending[$key].Count) { $pending.Remove($key) }
    }
    if ($restore[$path]) {
        $text = $original -join "`n"
        if ((Get-LfBlob $text) -cne $native[$path]) { throw "Cannot restore upstream blob for $path" }
    }
}
if ($pending.Count) { throw "Missing fix markers: $($pending.Keys -join ', ')" }
$targets = [xml](Get-Content -LiteralPath (Join-Path $PSScriptRoot 'Edition.targets') -Raw -Encoding UTF8)
$items = @{}
foreach ($node in $targets.SelectNodes('//*[@Include]')) {
    $path = 'Source/' + $node.GetAttribute('Include').Replace('\','/')
    if ($path -notlike 'Source/Edition/Fixes/*') { continue }
    if (!$owners.ContainsKey($path) -or $items.ContainsKey($path)) { throw "Orphan or duplicate fix item $path" }
    $items[$path] = $true
}
foreach ($path in $owners.Keys) {
    if ($path -like 'Source/Edition/Fixes/*' -and !$items.ContainsKey($path)) { throw "Missing fix item $path" }
}
Write-Output "Edition fixes: $($ids.Count) active, $($owners.Count) files, upstream $baseline."
