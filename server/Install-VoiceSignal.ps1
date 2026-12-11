# Installs / removes the scheduled task that runs the MXB TrackTalk signalling service on this machine.
#   .\Install-VoiceSignal.ps1            task <TaskPath>MXBUI-VoiceSignal (SYSTEM, at startup, restarts on failure) + start
#   .\Install-VoiceSignal.ps1 -Uninstall stop and remove the task (nothing else is changed)
# Public only through a reverse proxy / tunnel to http://localhost:<Port> (WebSockets).
param([switch]$Uninstall, [int]$Port = 8791, [string]$TaskPath = '\MXB-TrackTalk\')
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$name = 'MXBUI-VoiceSignal'; $path = $TaskPath
if ($Uninstall) {
    if (Get-ScheduledTask -TaskName $name -TaskPath $path -ErrorAction SilentlyContinue) {
        Stop-ScheduledTask -TaskName $name -TaskPath $path -ErrorAction SilentlyContinue
        Unregister-ScheduledTask -TaskName $name -TaskPath $path -Confirm:$false
        'Task removed'
    } else { 'Task not installed' }
    return
}
$script = Join-Path $PSScriptRoot 'Start-VoiceSignal.ps1'
$ps = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$action = New-ScheduledTaskAction -Execute $ps -Argument "-NoProfile -ExecutionPolicy Bypass -File `"$script`" -Port $Port"
$trigger = New-ScheduledTaskTrigger -AtStartup
$principal = New-ScheduledTaskPrincipal -UserId 'S-1-5-18' -LogonType ServiceAccount -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit ([TimeSpan]::Zero) -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1) -StartWhenAvailable -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName $name -TaskPath $path -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Description 'MXB TrackTalk signalling service' -Force | Out-Null
Start-ScheduledTask -TaskName $name -TaskPath $path
'Task installed and started'
