<#
.SYNOPSIS
    Undoes install.ps1: stops the program and removes it, and gives the Mbox 2 back to its normal driver.
    Asks Windows for administrator rights.

    usbipd-win and usbip-win2: Windows doesn't know which programs need them. This offers to remove one only if install.ps1
    installed it and nothing else is seen using it (another shared or connected device). Otherwise it stays.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File "C:\Program Files\Mbox2Usb\uninstall.ps1"
#>
[CmdletBinding()]
param([switch]$Elevated)  # Internal: the elevated half.

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # its bars make the window flash
$installDir = Join-Path $env:ProgramFiles 'Mbox2Usb'
$target = Join-Path $installDir 'mbox2usbw.exe'
$asio = Join-Path $installDir 'mbox2fullasio.dll'
$usbipd = Join-Path $env:ProgramFiles 'usbipd-win\usbipd.exe'
$usbip = Join-Path $env:ProgramFiles 'USBip\usbip.exe'
$taskName = 'Mbox 2 Open Driver'
$settingsKey = 'HKLM:\SOFTWARE\Mbox2Usb'

if (-not $Elevated) {
    Write-Host 'Asking Windows for administrator rights...'
    try { $process = Start-Process powershell -Verb RunAs -WorkingDirectory $env:SystemRoot -Wait -PassThru -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass',
        '-File', "`"$PSCommandPath`"", '-Elevated' }
    catch { Write-Host 'Windows did not get your permission, so nothing was changed.' -ForegroundColor Yellow; exit 1 }
    if ($process.ExitCode) { Write-Host 'Uninstalling was not finished.' -ForegroundColor Red; exit 1 }
    # The ASIO driver's settings. Here, as the elevated half may run as another user.
    Remove-Item 'HKCU:\Software\Mbox2Usb' -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host 'Uninstalled.' -ForegroundColor Green
    exit 0
}

# Signs that someone else uses a helper program. If in doubt, yes.
function Test-UsbipdInUse {
    try { return [bool](& $usbipd state | ConvertFrom-Json).Devices.Where({ ($_.PersistedGuid -or $_.ClientIPAddress) -and $_.InstanceId -notlike 'USB\VID_0DBA&PID_3000\*' }) }
    catch { return $true }
}
function Test-UsbipInUse {
    try { return [bool]((& $usbip port) -match '^Port ') } catch { return $true }
}
function Remove-Helper($id, $name, $file, $in_use) {
    if (-not (Test-Path $file)) { return }
    if (-not (Get-ItemProperty $settingsKey -ErrorAction SilentlyContinue).$id) { Write-Host "$name stays: it wasn't installed by this installer."; return }
    if ($in_use) { Write-Host "$name stays: another device is using it."; return }
    if ((Read-Host "$name was installed for the Mbox 2, and nothing else seems to use it. Remove it too? (y/N)") -notmatch '^\s*y') { return }
    & winget uninstall --exact --id $id
    if (Test-Path $file) { Write-Host "$name is still there. Remove it in Windows' settings, under Apps." -ForegroundColor Yellow }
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
    if (Test-Path $asio) { Start-Process regsvr32 -ArgumentList '/s', '/u', "`"$asio`"" -Wait }
    if (Test-Path $usbipd) {
        & $usbipd unbind --hardware-id 0dba:3000
        if ($LASTEXITCODE) { Write-Host 'The Mbox 2 was not given back. With it plugged in, run as administrator: usbipd unbind --hardware-id 0dba:3000' -ForegroundColor Yellow }
        else { Write-Host 'The Mbox 2 is back on its normal driver.' }
    }
    foreach ($folder in $installDir, (Join-Path $env:LOCALAPPDATA 'Mbox2Usb')) {
        for ($i = 0; Test-Path $folder; ++$i) {
            try { Remove-Item $folder -Recurse -Force } catch { if ($i -ge 5) { throw "$folder is in use. Close your music programs and run this again." }; Start-Sleep 1 }
        }
    }
    if (Test-Path $usbip) { Remove-Helper 'vadimgrn.usbip-win2' 'usbip-win2' $usbip (Test-UsbipInUse) }
    if (Test-Path $usbipd) { Remove-Helper 'dorssel.usbipd-win' 'usbipd-win' $usbipd (Test-UsbipdInUse) }
    if (Test-Path $settingsKey) { Remove-Item $settingsKey -Recurse -Force }
    Write-Host "`nUninstalled. This window closes by itself." -ForegroundColor Green
    Start-Sleep 6
} catch {
    Write-Host "Not finished: $_" -ForegroundColor Red
    Read-Host 'Press Enter to close this window' | Out-Null
    exit 1
}
