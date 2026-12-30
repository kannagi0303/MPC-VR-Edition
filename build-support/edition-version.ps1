param([ValidateSet('AudioRenderer','VideoRenderer')][string]$Renderer)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$manifest = Get-Content -LiteralPath (Join-Path $root 'ControlCenter\Cargo.toml') -Raw
$package = [regex]::Match($manifest, '(?ms)^\[package\]\s*(.*?)(?=^\[|\z)').Groups[1].Value
if ($package -notmatch '(?m)^version\s*=\s*"(\d+\.\d+\.\d+)"\s*$') { throw 'Expected a numeric Edition release version.' }
$version = $Matches[1]
if (!$Renderer) { return $version }
$numbers = $version.Replace('.', ',') + ',0'
$header = @"
#define EDITION_VERSION "$version"
#define EDITION_VERSION_NUM $numbers

"@
$dir = Join-Path $root "$Renderer\_bin"
$null = New-Item -ItemType Directory -Path $dir -Force
$path = Join-Path $dir 'EditionVersion.h'
if (!(Test-Path -LiteralPath $path) -or [IO.File]::ReadAllText($path) -cne $header) {
    [IO.File]::WriteAllText($path, $header, [Text.Encoding]::ASCII)
}
