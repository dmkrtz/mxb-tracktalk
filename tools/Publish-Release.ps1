<#
.SYNOPSIS
  Publishes a GitHub release of MXB TrackTalk by the rule (owner 2026-12-16):
    Preview = only the playable plugin ZIP for manual installation  ->  mxb-tracktalk-preview-<version>.zip  (pre-release)
    Stable  = ZIP + setup + checksums                               ->  mxb-tracktalk-<version>.zip, MXB-TrackTalk-Setup.exe, SHA256SUMS.txt
  The update channel files (update JSON + .sig + update ZIPs, release "updates") are not touched here - MXB-UI's
  tools\Publish-Site.ps1 does that. Nothing else is ever uploaded to a preview (no setup, no SDK, no checksums).
.EXAMPLE
  .\tools\Publish-Release.ps1 -Channel preview -Version 1.0.29 -Zip C:\path\plugin.zip
  .\tools\Publish-Release.ps1 -Channel stable  -Version 1.0.29 -Zip C:\path\plugin.zip -Setup C:\path\MXB-TrackTalk-Setup.exe
#>
param(
    [Parameter(Mandatory)][ValidateSet('preview', 'stable')][string]$Channel,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$Zip,
    [string]$Setup = '',
    [string]$Repo = 'dmkrtz/mxb-tracktalk',
    [string]$Notes = '',
    [switch]$DryRun    # only check and show what would be uploaded - no release is created
)
Set-StrictMode -Version Latest; $ErrorActionPreference = 'Stop'
if ($Version -notmatch '^\d+(\.\d+)+$') { throw "Version '$Version' is not like 1.0.29" }
if (-not (Test-Path -LiteralPath $Zip)) { throw "ZIP not found: $Zip" }
$tag = "v$Version"
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('mxbrel-' + [guid]::NewGuid().ToString('N')); New-Item -ItemType Directory $tmp | Out-Null
try {
    if ($Channel -eq 'preview') {
        if ($Setup) { throw 'A preview has no setup - only the ZIP (use -Channel stable)' }
        $zipName = "mxb-tracktalk-preview-$Version.zip"
        Copy-Item -LiteralPath $Zip (Join-Path $tmp $zipName)
        $assets = @(Join-Path $tmp $zipName); $flags = @('--prerelease')
    } else {
        if (-not $Setup -or -not (Test-Path -LiteralPath $Setup)) { throw 'Stable needs the setup: -Setup <MXB-TrackTalk-Setup.exe>' }
        $zipName = "mxb-tracktalk-$Version.zip"
        Copy-Item -LiteralPath $Zip (Join-Path $tmp $zipName)
        Copy-Item -LiteralPath $Setup (Join-Path $tmp 'MXB-TrackTalk-Setup.exe')
        $sums = foreach ($n in $zipName, 'MXB-TrackTalk-Setup.exe') { '{0}  {1}' -f (Get-FileHash (Join-Path $tmp $n) -Algorithm SHA256).Hash.ToLowerInvariant(), $n }
        $sums | Set-Content (Join-Path $tmp 'SHA256SUMS.txt') -Encoding ascii
        $assets = @($zipName, 'MXB-TrackTalk-Setup.exe', 'SHA256SUMS.txt') | ForEach-Object { Join-Path $tmp $_ }; $flags = @('--latest')
    }
    $nf = Join-Path $tmp 'notes.md'
    $text = if ($Notes) { $Notes } elseif ($Channel -eq 'preview') { "Preview ${Version}: the plugin ZIP for manual installation (copy the plugins folder into the game folder)." } else { "MXB TrackTalk ${Version}." }
    Set-Content $nf $text -Encoding utf8
    if ($DryRun) { "DRY RUN $tag ($Channel) on $Repo - would upload:"; $assets | ForEach-Object { '  ' + (Split-Path $_ -Leaf) + '  (' + (Get-Item $_).Length + ' bytes)' }; return }
    $tags = @(gh release list --repo $Repo --limit 200 --json tagName --jq '.[].tagName')
    if ($tags -contains $tag) { gh release upload $tag --repo $Repo --clobber @assets }
    else { gh release create $tag --repo $Repo --title "MXB TrackTalk $Version$(if ($Channel -eq 'preview') { ' (Preview)' })" --notes-file $nf @flags @assets }
    if ($LASTEXITCODE -ne 0) { throw 'release failed' }
    "release ${tag} ($Channel): https://github.com/$Repo/releases/tag/$tag"
} finally { Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
