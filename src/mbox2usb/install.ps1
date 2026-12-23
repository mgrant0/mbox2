<#
.SYNOPSIS
    Sets up a full-size Digidesign Mbox 2 (Avid firmware) as a standard Windows sound and MIDI device.
    Asks Windows for administrator rights. Undo with uninstall.ps1. NOT for the Mbox 2 Mini, Micro or Pro.

.DESCRIPTION
    1. Installs what is missing, with winget: usbipd-win (it brings VirtualBox's signed USB driver) and usbip-win2 0.9.8.1
       (a signed virtual USB port). winget shows their licence terms.
    2. Puts the VirtualBox USB driver on the Mbox 2. Windows ties that to the USB socket: after moving the Mbox 2 to
       another socket, run this again. Avid's own driver can't use the Mbox 2 until uninstall.ps1 has run.
    3. Copies mbox2usbw.exe to C:\Program Files\Mbox2Usb and starts it at every sign-in, without administrator rights
       (Task Scheduler, "Mbox 2 Open Driver"). A second task, "Mbox 2 Open Driver startup", runs for a moment when Windows
       starts: Windows loads the USB driver too early then, and this starts it again. That one has system rights.
    4. Registers mbox2fullasio.dll, the ASIO driver "Mbox 2" for low delay in music programs (64-bit).
    Nothing is written to the Mbox 2: its firmware stays as it is.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File install.ps1
#>
[CmdletBinding()]
param(
    # Internal: the elevated half, given the program to install.
    [string]$Elevated
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # its bars make the window flash
$installDir = Join-Path $env:ProgramFiles 'Mbox2Usb'
$target = Join-Path $installDir 'mbox2usbw.exe'
$asio = Join-Path $installDir 'mbox2fullasio.dll'
$usbip = Join-Path $env:ProgramFiles 'USBip\usbip.exe'
$usbipd = Join-Path $env:ProgramFiles 'usbipd-win\usbipd.exe'
$taskName = 'Mbox 2 Open Driver'
$repairName = 'Mbox 2 Open Driver startup'
$settingsKey = 'HKLM:\SOFTWARE\Mbox2Usb'  # which helper programs were installed here, for uninstall.ps1

if (-not $Elevated) {
    # Next to this script in a release, in the build folder when run from the source code.
    $program = @((Join-Path $PSScriptRoot 'mbox2usbw.exe'), (Join-Path $PSScriptRoot '..\..\build-full\Release\mbox2usbw.exe')) |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $program) { throw 'mbox2usbw.exe not found. Unpack the whole download, or build it first (see src\mbox2full\CMakeLists.txt).' }
    $program = (Resolve-Path $program).Path
    if (-not (Test-Path (Join-Path (Split-Path $program) 'mbox2fullasio.dll'))) { throw 'mbox2fullasio.dll is missing next to mbox2usbw.exe.' }
    Write-Host 'Asking Windows for administrator rights...'
    try { $process = Start-Process powershell -Verb RunAs -Wait -PassThru -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass',
        '-File', "`"$PSCommandPath`"", '-Elevated', "`"$program`"" }
    catch { Write-Host 'Windows did not get your permission, so nothing was changed.' -ForegroundColor Yellow; exit 1 }
    if ($process.ExitCode) { Write-Host 'The installation was not finished.' -ForegroundColor Red; exit 1 }
    Write-Host 'Installed.' -ForegroundColor Green
    exit 0
}

function Get-Mbox { Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object InstanceId -like 'USB\VID_0DBA&PID_3000\*' }
function Get-Service-Of($device) { ($device | Get-PnpDeviceProperty -KeyName DEVPKEY_Device_Service).Data }
function Install-Tool($id, $version, $file, $page) {
    if (Get-Command winget -ErrorAction SilentlyContinue) {
        $arguments = 'install', '--exact', '--id', $id
        if ($version) { $arguments += '--version', $version }
        & winget @arguments
    }
    if (-not (Test-Path $file)) { throw "$id isn't installed. Install it from $page, then run this again." }
    New-Item $settingsKey -Force | Out-Null
    New-ItemProperty $settingsKey -Name $id -Value 1 -PropertyType DWord -Force | Out-Null
}

try {
    if (-not [Environment]::Is64BitOperatingSystem -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') { throw 'This needs 64-bit Windows on an Intel or AMD processor.' }

    Write-Host "`n1. Helper programs" -ForegroundColor Cyan
    if (Test-Path $usbipd) { Write-Host 'usbipd-win is installed.' }
    else { Install-Tool 'dorssel.usbipd-win' $null $usbipd 'https://github.com/dorssel/usbipd-win/releases' }
    # Older versions of usbip-win2 can corrupt memory and crash Windows.
    $version = if (Test-Path $usbip) { [version]((& $usbip --version | Select-Object -First 1).Trim()) }
    if ($version -and $version -lt [version]'0.9.8.1') { throw "usbip-win2 $version is installed; it can crash Windows. Uninstall it in Windows' settings, restart, then run this again." }
    if ($version) { Write-Host "usbip-win2 $version is installed." }
    else { Install-Tool 'vadimgrn.usbip-win2' '0.9.8.1' $usbip 'https://github.com/vadimgrn/usbip-win2/releases' }

    Write-Host "`n2. USB driver for the Mbox 2" -ForegroundColor Cyan
    # A copy that is already running has to let go of the Mbox 2 first.
    if (Test-Path $target) { Start-Process $target -ArgumentList '--stop' -Wait }
    $told = $false
    while (-not ($mbox = Get-Mbox)) {
        if (-not $told) { Write-Host 'Plug in the Mbox 2 now, in the USB socket you want to keep using...' -ForegroundColor Yellow }
        $told = $true
        Start-Sleep 1
    }
    if ((Get-Service-Of $mbox) -ne 'VBoxUSB') {
        & $usbipd bind --force --hardware-id 0dba:3000
        if ($LASTEXITCODE) { throw 'usbipd could not take over the Mbox 2.' }
        for ($i = 0; $i -lt 20 -and (Get-Service-Of (Get-Mbox)) -ne 'VBoxUSB'; ++$i) { Start-Sleep 1 }
        if ((Get-Service-Of (Get-Mbox)) -ne 'VBoxUSB') { throw 'The driver did not start. Unplug the Mbox 2, plug it into the same socket and run this again.' }
    }
    Write-Host 'The driver is in place.'

    Write-Host "`n3. Program" -ForegroundColor Cyan
    New-Item -ItemType Directory -Force $installDir | Out-Null
    Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue | Stop-ScheduledTask
    for ($i = 0; ; ++$i) {
        try { Copy-Item $Elevated $target -Force; break } catch { if ($i -ge 5) { throw }; Start-Sleep 1 }
    }
    Copy-Item (Join-Path $PSScriptRoot 'uninstall.ps1') $installDir -Force
    # A music program may have the old ASIO driver loaded: then it can be renamed, but not overwritten.
    Get-ChildItem $installDir -Filter '*.old' | Remove-Item -Force -ErrorAction SilentlyContinue
    if (Test-Path $asio) { Move-Item $asio "$asio.$(Get-Random).old" }
    Copy-Item (Join-Path (Split-Path $Elevated) 'mbox2fullasio.dll') $asio
    Get-ChildItem $installDir | Unblock-File  # else Windows may ask about every start of a downloaded program
    if ((Start-Process regsvr32 -ArgumentList '/s', "`"$asio`"" -Wait -PassThru).ExitCode) { throw 'Windows did not accept the ASIO driver.' }
    Register-ScheduledTask -TaskName $repairName -Action (New-ScheduledTaskAction -Execute $target -Argument '--repair') `
        -Trigger (New-ScheduledTaskTrigger -AtStartup) -Principal (New-ScheduledTaskPrincipal -UserId 'S-1-5-18' -LogonType ServiceAccount) `
        -Settings (New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 5) -Priority 4) `
        -Force -Description "Starts the Mbox 2's USB driver again if it failed while Windows was starting." | Out-Null
    $repair = Start-Process $target -ArgumentList '--repair' -Wait -PassThru
    if ($repair.ExitCode) { throw 'The USB driver does not start. Unplug the Mbox 2, plug it into the same socket and run this again.' }
    $action = New-ScheduledTaskAction -Execute $target -Argument '--auto'
    $trigger = New-ScheduledTaskTrigger -AtLogOn
    $principal = New-ScheduledTaskPrincipal -GroupId 'S-1-5-32-545' -RunLevel Limited  # whoever signs in
    # Priority 4 is the normal one; Task Scheduler's default is below that.
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) `
        -Priority 4 -MultipleInstances IgnoreNew -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1)
    Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force `
        -Description 'Shows the Mbox 2 to Windows as a standard USB sound and MIDI device.' | Out-Null
    Start-ScheduledTask -TaskName $taskName
    Write-Host "Installed in $installDir. Connecting the Mbox 2..."

    $sound = $null
    for ($i = 0; $i -lt 40 -and -not $sound; ++$i) {
        Start-Sleep 1
        $sound = Get-PnpDevice -Class AudioEndpoint -PresentOnly -ErrorAction SilentlyContinue | Where-Object FriendlyName -like '*Mbox 2)'
    }
    if (-not $sound) { throw "The program is installed, but Windows doesn't show the Mbox 2 yet. Its log: %LOCALAPPDATA%\Mbox2Usb\driver.log" }
    Write-Host "`nDone. Windows now has:" -ForegroundColor Green
    $sound | ForEach-Object { Write-Host "  $($_.FriendlyName)" }
    Write-Host "Choose it in Windows' sound settings. In a music program, choose the ASIO driver `"Mbox 2`" for low delay."
    Write-Host 'It connects by itself from now on.'
    Write-Host 'This window closes by itself.'
    Start-Sleep 6
} catch {
    Write-Host "`nNot finished: $_" -ForegroundColor Red
    Read-Host 'Press Enter to close this window' | Out-Null
    exit 1
}
