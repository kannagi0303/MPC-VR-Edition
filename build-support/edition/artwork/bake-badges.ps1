# Optional Windows artwork authoring. Standard builds use the baked .rle files.
# Segoe UI for badges. -IncludeTitle also needs Baskerville Old Face.
param(
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\..\..\Source\Edition'),
    [switch]$IncludeTitle
)
$ErrorActionPreference = 'Stop'
$destination = (Resolve-Path -LiteralPath $OutputDirectory).Path
$oldDestination = $env:EditionMarkDestination
$oldTitle = $env:EditionMarkTitle
Push-Location -LiteralPath $PSScriptRoot
try {
    # Windows PowerShell uses the same System.Drawing rasterizer as the originals.
    $env:EditionMarkDestination = $destination
    $env:EditionMarkTitle = [int]$IncludeTitle.IsPresent
    powershell.exe -NoProfile -NonInteractive -Command {
        $ErrorActionPreference = 'Stop'
        Add-Type -Path @('.\EditionBadges.cs','.\EditionTitle.cs') -ReferencedAssemblies System.Drawing
        [EditionBadges]::Bake((Join-Path $env:EditionMarkDestination 'PlaybackBadges.rle'))
        if ($env:EditionMarkTitle -eq '1') {
            [EditionTitle]::Bake((Join-Path $env:EditionMarkDestination 'StartupMark.rle'))
        }
    }
    if ($LASTEXITCODE) { throw 'Edition artwork generation failed.' }
} finally {
    $env:EditionMarkDestination = $oldDestination
    $env:EditionMarkTitle = $oldTitle
    Pop-Location
}
