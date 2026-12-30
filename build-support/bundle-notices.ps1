# SPDX-License-Identifier: GPL-3.0-or-later
# Run only for the combined package. Building the video filter alone needs no Rust toolchain.

function Get-ControlNotices {
    $target = 'x86_64-pc-windows-msvc'
    Push-Location (Join-Path (Split-Path -Parent $PSScriptRoot) 'ControlCenter')
    try {
        # Use the selected target's normal dependency graph. Cargo.lock also contains
        # development tools and packages for other platforms. Never emit local paths.
        $tree = cargo tree --offline --locked --target $target --edges normal,no-proc-macro --prefix none --format '{p}'
        if ($LASTEXITCODE -ne 0) { throw 'Cannot read the locked Control Center dependencies.' }
        $metadata = cargo metadata --offline --locked --format-version 1 --filter-platform $target
        if ($LASTEXITCODE -ne 0) { throw 'Cannot locate the locked Control Center dependencies.' }
        $packages = @{}
        foreach ($p in ($metadata | ConvertFrom-Json).packages) {
            $id = $p.name + '@' + $p.version
            if ($packages.ContainsKey($id)) { throw "Ambiguous source for $id" }
            $packages[$id] = $p
        }
    } finally { Pop-Location }

    $ids = foreach ($line in $tree) {
        if ($line -notmatch '^(\S+) v(\S+)') { throw "Unexpected cargo tree output" }
        if ($Matches[1] -ne 'mpc-control-center') { $Matches[1] + '@' + $Matches[2] }
    }
    $ids = @($ids | Sort-Object -Unique)
    if (!$ids.Count -or !($ids -like 'gpui-vitra@*')) { throw 'Missing Control Center dependency graph.' }
    $groups = [ordered]@{}
    $text = New-Object Text.StringBuilder
    [void]$text.AppendLine('## MPC Control Center')
    [void]$text.AppendLine()
    [void]$text.AppendLine('The table lists the Windows x64 application dependencies and their declared licenses. Source links point to the versions used in this build. Identical notice texts are grouped below.')
    [void]$text.AppendLine()
    [void]$text.AppendLine('| Source | License expression |')
    [void]$text.AppendLine('| --- | --- |')
    foreach ($id in $ids) {
        $p = $packages[$id]
        if (!$p.license) { throw "Missing license identifier for $id" }
        $dir = [IO.Path]::GetDirectoryName($p.manifest_path)
        if ($p.source -match '^git\+https://github.com/kannagi0303/gpui-vitra\.git.*#([a-f0-9]{40})$') {
            $url = 'https://github.com/kannagi0303/gpui-vitra/tree/' + $Matches[1]
        } elseif ($p.source -eq 'registry+https://github.com/rust-lang/crates.io-index') {
            $url = "https://crates.io/crates/$($p.name)/$($p.version)"
        } else { throw "Review source for $id before packaging." }
        [void]$text.AppendLine("| [$id]($url) | $($p.license) |")
        $paths = @([IO.Directory]::GetFiles($dir) | Where-Object {
            [IO.Path]::GetFileName($_) -match '^(LICEN[CS]E|COPYING|UNLICENSE|COPYRIGHT|NOTICE)([._-]|$)'
        } | Sort-Object)
        if ($id -eq 'taffy@0.16.1') {
            # https://github.com/DioxusLabs/taffy/blob/d0ab9cf7344d702d2d24774d31e5237bde989c14/LICENSE
            $paths = @(Join-Path $PSScriptRoot 'LICENSE-taffy.txt')
        } elseif ($p.name -eq 'rust-i18n-support') {
            $parent = $packages['rust-i18n@' + $p.version]
            $paths = @(Join-Path ([IO.Path]::GetDirectoryName($parent.manifest_path)) 'LICENSE')
        } elseif ($id -eq 'seahash@4.1.0' -and !$paths.Count) {
            # This crate declares MIT but ships no license file. Preserve the
            # manifest author credits without guessing a copyright year.
            $mit = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'LICENSE-taffy.txt'))
            $notice = "MIT License`n`nAuthors listed by SeaHash: ticki and Tom Almeida.`n`n" + $mit.Substring($mit.IndexOf('Permission is hereby granted'))
            $groups[$notice] = @($id)
            continue
        } elseif (!$paths.Count -and $p.license -match '^(MIT OR Apache-2.0|MIT/Apache-2.0)$') {
            # Some workspaces publish neither license in their crates. Include
            # the standard Apache 2.0 terms under the offered alternative.
            $apache = $packages[($ids -like 'anyhow@*')[0]]
            $paths = @(Join-Path ([IO.Path]::GetDirectoryName($apache.manifest_path)) 'LICENSE-APACHE')
        }
        if (!$paths.Count) { throw "Review missing license text for $id" }
        foreach ($path in $paths) {
            $notice = [IO.File]::ReadAllText($path).Replace("`r`n", "`n").TrimEnd()
            if (!$notice.Length) { throw "Empty notice for $id" }
            if (!$groups.Contains($notice)) { $groups[$notice] = @() }
            $groups[$notice] += $id
        }
    }
    foreach ($entry in $groups.GetEnumerator()) {
        [void]$text.AppendLine()
        [void]$text.AppendLine('### ' + ($entry.Value -join ', '))
        [void]$text.AppendLine()
        [void]$text.AppendLine('~~~~~~~~text')
        [void]$text.AppendLine($entry.Key)
        [void]$text.AppendLine('~~~~~~~~')
    }
    $text.ToString()
}

function Update-BundleNotices([string]$Path) {
    $original = [IO.File]::ReadAllText($Path)
    $marker = '<!-- Combined package notices -->'
    $base = $original
    $offset = $base.IndexOf($marker, [StringComparison]::Ordinal)
    if ($offset -ge 0) { $base = $base.Substring(0, $offset) }
    if (!$base.Contains('## GNU General Public License') -or !$base.Contains('## SVDLUT FiveK sRGB')) {
        throw 'Missing Video Renderer notices. Rebuild the video renderer before packaging.'
    }
    $base = $base -replace '^# MPC Video Renderer Edition(?=\r?\n)', '# MPC-VR-Edition'
    $audio = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'audio-notices.md'))
    $combined = ($base.TrimEnd(), $marker, $audio.TrimEnd(), (Get-ControlNotices)) -join "`r`n`r`n"
    if ($original -cne $combined) {
        $temp = $Path + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
        try {
            [IO.File]::WriteAllText($temp, $combined, [Text.UTF8Encoding]::new($false))
            [IO.File]::Replace($temp, $Path, [System.Management.Automation.Language.NullString]::Value)
        } finally {
            if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp -Force }
        }
    }
}
