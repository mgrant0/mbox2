<#
.SYNOPSIS
    Puts everything a user needs into build-full\package\Mbox2-Windows-VERSION.zip, with a SHA-256 next to it. Build first.
#>
param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
if ($Version -match '^[0-9a-f]{40}$') { $Version = $Version.Substring(0, 7) }
if ($Version -notmatch '^[\w.-]+$') { throw "Not a usable version: $Version" }
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$out = Join-Path $repo 'build-full\package'
$name = "Mbox2-Windows-$Version"
$folder = Join-Path $out $name
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory $folder | Out-Null
foreach ($file in 'build-full\Release\mbox2usbw.exe', 'build-full\Release\mbox2fullasio.dll', 'src\mbox2usb\install.ps1', 'src\mbox2usb\uninstall.ps1',
    'src\mbox2usb\Install.cmd', 'src\mbox2usb\Uninstall.cmd') { Copy-Item (Join-Path $repo $file) $folder }
Copy-Item (Join-Path $repo 'LICENSE') (Join-Path $folder 'LICENSE.txt')
@"
Full-size Digidesign Mbox 2 on Windows 11, version $Version. Experimental.

ONLY for the full-size Mbox 2 (with MIDI and S/PDIF sockets), not the Mini, Micro or Pro.

1. Unpack the whole zip into a folder.
2. Save your work, and plug the Mbox 2 into the USB socket you want to keep using.
3. Double-click Install.cmd. Windows may warn that it doesn't know the program: it isn't signed.
4. In Windows' sound settings choose "Mbox 2"; in a music program choose the ASIO driver "Mbox 2".

This uses two drivers from other projects, usbipd-win and usbip-win2, which the installer downloads if they are missing. A crash of
Windows (blue screen) is unlikely but possible.

To remove it: Uninstall.cmd.

Guide, help and source code: https://github.com/mgrant0/mbox2
Free software under the GNU GPL version 3, without any warranty; see LICENSE.txt. Not affiliated with Avid or Digidesign.
"@ -replace "(?<!`r)`n", "`r`n" | Set-Content (Join-Path $folder 'README.txt') -Encoding ascii
$zip = Join-Path $out "$name.zip"
Compress-Archive $folder $zip
"$((Get-FileHash $zip -Algorithm SHA256).Hash.ToLower())  $name.zip" | Set-Content "$zip.sha256" -Encoding ascii
Get-ChildItem $out -File | ForEach-Object { "$($_.Name)  $($_.Length) bytes" }
