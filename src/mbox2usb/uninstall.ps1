<#
.SYNOPSIS
    Undoes install.ps1: stops the program and removes it, and gives the Mbox 2 back to its normal driver.
    Asks Windows for administrator rights. usbipd-win and usbip-win2 stay installed, as other programs may use them.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File "C:\Program Files\Mbox2Usb\uninstall.ps1"
#>
[CmdletBinding()]
param([switch]$Elevated)  # Internal: the elevated half.

$ErrorActionPreference = 'Stop'
$installDir = Join-Path $env:ProgramFiles 'Mbox2Usb'
$target = Join-Path $installDir 'mbox2usbw.exe'
$usbipd = Join-Path $env:ProgramFiles 'usbipd-win\usbipd.exe'
$taskName = 'Mbox 2 Open Driver'

if (-not $Elevated) {
    Write-Host 'Asking Windows for administrator rights...'
    Start-Process powershell -Verb RunAs -WorkingDirectory $env:SystemRoot -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-NoExit',
        '-File', "`"$PSCommandPath`"", '-Elevated'
    return
}

try {
    if (Test-Path $target) { Start-Process $target -ArgumentList '--stop' -Wait }
    foreach ($name in $taskName, "$taskName startup") {
        if (Get-ScheduledTask -TaskName $name -ErrorAction SilentlyContinue) {
            Stop-ScheduledTask -TaskName $name
            Unregister-ScheduledTask -TaskName $name -Confirm:$false
        }
    }
    Write-Host 'Stopped; it no longer starts at sign-in.'
    if (Test-Path $usbipd) {
        & $usbipd unbind --hardware-id 0dba:3000
        if ($LASTEXITCODE) { Write-Host 'The Mbox 2 was not given back. With it plugged in, run as administrator: usbipd unbind --hardware-id 0dba:3000' -ForegroundColor Yellow }
        else { Write-Host 'The Mbox 2 is back on its normal driver.' }
    }
    foreach ($folder in $installDir, (Join-Path $env:LOCALAPPDATA 'Mbox2Usb')) {
        for ($i = 0; Test-Path $folder; ++$i) {
            try { Remove-Item $folder -Recurse -Force } catch { if ($i -ge 5) { throw }; Start-Sleep 1 }
        }
    }
    Write-Host "`nUninstalled." -ForegroundColor Green
    Write-Host 'If nothing else needs them, remove the two helper programs with:'
    Write-Host '  winget uninstall vadimgrn.usbip-win2'
    Write-Host '  winget uninstall dorssel.usbipd-win'
} catch {
    Write-Host "Not finished: $_" -ForegroundColor Red
}
