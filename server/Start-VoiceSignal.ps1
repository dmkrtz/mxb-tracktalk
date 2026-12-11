# Starts the MXB TrackTalk signalling service (signal.js). Reads VOICE_TOKEN_SECRET (and the optional admin login hash) from
# DPAPI files (LocalMachine scope) in the secrets folder and hands them to node only through the process environment - never
# on the command line, never logged. Runs in the foreground (for a scheduled task as SYSTEM). Listens on 127.0.0.1:<Port>;
# public only through a reverse proxy / tunnel (WebSockets).
# Paths: parameters, else server\local.settings.json next to this script (not in git): {"secrets", "node", "logFile"}.
param([int]$Port = 8791, [string]$SecretsDir = '', [string]$Node = '', [string]$LogFile = '')
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Security
$here = $PSScriptRoot
$cfgFile = Join-Path $here 'local.settings.json'
$cfg = if (Test-Path -LiteralPath $cfgFile) { Get-Content -LiteralPath $cfgFile -Raw | ConvertFrom-Json } else { $null }
function Get-Cfg([string]$name) { if ($cfg -and $cfg.PSObject.Properties[$name]) { [string]$cfg.$name } else { '' } }
if (-not $SecretsDir) { $SecretsDir = Get-Cfg 'secrets' }
if (-not $Node) { $Node = Get-Cfg 'node' }
if (-not $Node) { $c = Get-Command node -ErrorAction SilentlyContinue | Select-Object -First 1; if ($c) { $Node = $c.Source } }
if (-not $LogFile) { $LogFile = Get-Cfg 'logFile' }
if (-not $LogFile) { $LogFile = Join-Path $here 'voice-signal.log' }
if (-not $SecretsDir) { throw 'secrets folder not set (-SecretsDir or local.settings.json)' }
if (-not $Node -or -not (Test-Path -LiteralPath $Node)) { throw 'node.exe not found (-Node, local.settings.json or PATH)' }
$secretFile = Join-Path $SecretsDir 'voice-token-secret.bin'
if (-not (Test-Path -LiteralPath $secretFile)) { throw "Secret file missing: $secretFile" }
$bytes = [Security.Cryptography.ProtectedData]::Unprotect([IO.File]::ReadAllBytes($secretFile), $null, 'LocalMachine')
$env:VOICE_TOKEN_SECRET = [Text.Encoding]::UTF8.GetString($bytes)
[Array]::Clear($bytes, 0, $bytes.Length)
# admin view login: only a scrypt hash (voice-admin-hash.bin), set by the operator
$adminFile = Join-Path $SecretsDir 'voice-admin-hash.bin'
if (Test-Path -LiteralPath $adminFile) {
    $hb = [Security.Cryptography.ProtectedData]::Unprotect([IO.File]::ReadAllBytes($adminFile), $null, 'LocalMachine')
    $env:VOICE_ADMIN_HASH = [Text.Encoding]::UTF8.GetString($hb); [Array]::Clear($hb, 0, $hb.Length)
}
try {
    & $Node (Join-Path $here 'signal.js') --port $Port --host 127.0.0.1 *>> $LogFile
} finally { Remove-Item Env:\VOICE_TOKEN_SECRET, Env:\VOICE_ADMIN_HASH -ErrorAction SilentlyContinue }