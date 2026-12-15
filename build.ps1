# Builds MXB TrackTalk (x64) with MinGW-w64 g++ (winlibs, UCRT, posix-seh) - the same compiler and flags as MXB-UI:
#   plugins\mxb_tracktalk.dlo                      the loader the game loads (src\ttloader.cpp)
#   plugins\mxb_tracktalk_data\tracktalk_core.dll  the voice chat (src\tracktalk.cpp), hot-swappable
#   plugins\mxb_tracktalk_data\...                 web page, WebView2Loader.dll, textures, fonts, licences
# Releases: winlibs GCC 16.2.0 UCRT posix-seh r3 - with it the result is the release file byte for byte.
#   .\build.ps1                 build into build\plugins
#   .\build.ps1 -Out <folder>   build into <folder> (MXB-UI's build: its dist\plugins)
# g++: the parameter -Gxx, else the environment variable MXBUI_GXX, else g++ from PATH.
[CmdletBinding()]
param([string]$Gxx = '', [string]$Out = '')
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if (-not $Gxx) { $Gxx = $env:MXBUI_GXX }
if (-not $Gxx -or -not (Test-Path -LiteralPath $Gxx)) {
    $c = Get-Command g++ -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($c) { $Gxx = $c.Source } else { throw 'g++ not found: pass -Gxx, set MXBUI_GXX or put MinGW-w64 (winlibs) on PATH' }
}
if (-not $Out) { $Out = Join-Path $root 'build\plugins' }
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path -LiteralPath $Out).Path
$common = @('-std=c++20', '-O2', '-Wall', '-Wno-unknown-pragmas', '-Wno-misleading-indentation', '-shared',
  '-D_WIN32_WINNT=0x0A00', '-DWINVER=0x0A00', '-static', '-static-libgcc', '-static-libstdc++',
  # reproducible: no link time stamp, no machine paths in the binaries (the same source gives the same files everywhere)
  '-Wl,--no-insert-timestamp', '-Wl,--disable-auto-image-base', "-ffile-prefix-map=$root=.")
$data = Join-Path $Out 'mxb_tracktalk_data'
if (Test-Path -LiteralPath $data) {
    # (only the folder this script makes: never follow a junction out of it)
    if ((Get-Item -LiteralPath $data -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "$data is a junction - not removed" }
    Remove-Item -LiteralPath $data -Recurse -Force
}
New-Item -ItemType Directory -Force (Join-Path $data 'web') | Out-Null
# the core: the voice chat (WebView2 for WebRTC, WinHTTP for the room token)
$core = $common + @('-I', (Join-Path $root 'third_party\webview2\include'), (Join-Path $root 'src\tracktalk.cpp'),
    '-o', (Join-Path $data 'tracktalk_core.dll'), '-lole32', '-lshell32', '-luuid', '-lpsapi', '-luser32', '-lwinhttp')
& $Gxx @core
if ($LASTEXITCODE -ne 0) { throw "compiler error in tracktalk.cpp ($LASTEXITCODE)" }
# the loader: what the game loads; runs a private copy of the core and takes a new one while the game runs
$loader = $common + @((Join-Path $root 'src\ttloader.cpp'), '-o', (Join-Path $Out 'mxb_tracktalk.dlo'), '-lshell32', '-lole32', '-luuid')
& $Gxx @loader
if ($LASTEXITCODE -ne 0) { throw "compiler error in ttloader.cpp ($LASTEXITCODE)" }
Copy-Item (Join-Path $root 'web\*') (Join-Path $data 'web') -Force
Copy-Item (Join-Path $root 'third_party\webview2\x64\WebView2Loader.dll') $data -Force
Copy-Item (Join-Path $root 'data\*') $data -Recurse -Force   # the card without MXB-UI: textures, fonts, licences
# the plugin's own translations (lang\<code>.json, { "English text": "translation" }): MXB-UI reads them from the data folder and
# shows TrackTalk's settings pages in the interface language
New-Item -ItemType Directory -Force (Join-Path $data 'lang') | Out-Null
foreach ($lf in @(Get-ChildItem (Join-Path $root 'lang') -Filter '*.json' | Sort-Object Name)) {   # (line ends as LF: the same files from every checkout)
    [IO.File]::WriteAllText((Join-Path $data "lang\$($lf.Name)"), ([IO.File]::ReadAllText($lf.FullName, [Text.Encoding]::UTF8) -replace "`r`n", "`n"), (New-Object Text.UTF8Encoding $false))
}
"MXB TrackTalk built: $(Join-Path $Out 'mxb_tracktalk.dlo'), $(Join-Path $data 'tracktalk_core.dll')"
