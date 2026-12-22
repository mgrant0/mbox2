<#
.SYNOPSIS
    Installs the ASIO driver for the full-size Mbox 2 (mbox2fullasio.dll) so DAWs such as Ableton Live list it as
    "Mbox 2 (Avid firmware)". Asks Windows for administrator rights for the last step.

.DESCRIPTION
    1. Builds mbox2fullasio.dll in build-full\ (cmake --build, Release), unless -NoBuild.
    2. Elevated (Windows shows its usual Yes/No prompt):
       - copies it to C:\Program Files\Mbox2FullAsio\, so rebuilding never touches the copy a DAW has loaded;
       - registers it with regsvr32, which writes two keys:
           HKCR\CLSID\{CE6E138C-8C4C-4AD4-A919-7CC67495C824}  (the COM class: the DLL's path)
           HKLM\SOFTWARE\ASIO\Mbox 2 (Avid firmware)      (the list DAWs read)
       - reads the keys back and prints them.
    The driver is an ordinary user-mode DLL: no kernel driver, no test signing, and Secure Boot,
    driver signature enforcement and Memory Integrity stay on. Close your DAW before reinstalling.
    Undo with src\mbox2full\uninstall.ps1.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File src\mbox2full\install.ps1
#>
[CmdletBinding()]
param(
    [switch]$NoBuild,
    # Internal: the elevated half, given the built DLL.
    [string]$Elevated
)

$ErrorActionPreference = 'Stop'
$installDir = Join-Path $env:ProgramFiles 'Mbox2FullAsio'
$clsid = '{CE6E138C-8C4C-4AD4-A919-7CC67495C824}'
$asioKey = 'HKLM:\SOFTWARE\ASIO\Mbox 2 (Avid firmware)'

if ($Elevated) {
    try {
        New-Item -ItemType Directory -Force $installDir | Out-Null
        $target = Join-Path $installDir 'mbox2fullasio.dll'
        # Earlier copies a DAW still had loaded were renamed aside; delete the ones that are free now.
        Get-ChildItem $installDir -Filter 'mbox2fullasio.dll.old-*' | ForEach-Object {
            try { Remove-Item $_.FullName -Force } catch { }
        }
        try {
            Copy-Item $Elevated $target -Force
        } catch {
            # A loaded DLL can't be overwritten but can be renamed; the DAW keeps using the old copy until it restarts.
            Rename-Item $target ("mbox2fullasio.dll.old-{0:yyyyMMddHHmmss}" -f (Get-Date))
            Copy-Item $Elevated $target -Force
            Write-Host 'A program had the old driver loaded; restart it to use the new one.' -ForegroundColor Yellow
        }
        Write-Host "Copied to $target"

        $regsvr32 = Join-Path $env:SystemRoot 'System32\regsvr32.exe'
        $p = Start-Process $regsvr32 -ArgumentList '/s', "`"$target`"" -Wait -PassThru
        if ($p.ExitCode -ne 0) { throw "regsvr32 failed with exit code $($p.ExitCode)" }

        $server = (Get-ItemProperty "Registry::HKEY_CLASSES_ROOT\CLSID\$clsid\InprocServer32").'(default)'
        $asio = Get-ItemProperty $asioKey
        Write-Host "HKCR\CLSID\$clsid\InprocServer32 = $server"
        Write-Host "HKLM\SOFTWARE\ASIO\Mbox 2 (Avid firmware): CLSID $($asio.CLSID), Description '$($asio.Description)'"
        if ($server -ne $target -or $asio.CLSID -ne $clsid) { throw 'The registry does not match what was installed.' }
        Write-Host "`nInstalled. In Ableton Live: Preferences > Audio > Driver Type ASIO, Audio Device 'Mbox 2 (Avid firmware)'." -ForegroundColor Green
    } catch {
        Write-Host "Install failed: $_" -ForegroundColor Red
    }
    return
}

$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$built = Join-Path $root 'build-full\Release\mbox2fullasio.dll'
if (-not $NoBuild) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    & $cmake -S $PSScriptRoot -B (Join-Path $root 'build-full') -A x64 | Out-Host
    & $cmake --build (Join-Path $root 'build-full') --config Release | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
}
if (-not (Test-Path $built)) { throw "$built not found; build it first." }

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    & $PSCommandPath -Elevated $built
} else {
    Write-Host "`nAsking Windows for administrator rights to install it..."
    Start-Process powershell -Verb RunAs -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-NoExit',
        '-File', "`"$PSCommandPath`"", '-Elevated', "`"$built`""
}
