<#
.SYNOPSIS
    Makes build-full\package\Mbox2-Setup-VERSION-ARCH.exe, with a SHA-256 next to it. Needs Inno Setup 6.7 or later. Build first:
    build-full (cmake -A x64) and build-x86 (cmake -A Win32, only the target mbox2fullasio); for ARM also build-arm64 (cmake -A ARM64).
#>
param([Parameter(Mandatory)][string]$Version, [ValidateSet('x64', 'arm64')][string]$Arch = 'x64')
$ErrorActionPreference = 'Stop'
if ($Version -match '^[0-9a-f]{40}$') { $Version = $Version.Substring(0, 7) }
if ($Version -notmatch '^[\w.-]+$') { throw "Not a usable version: $Version" }
$numbers = if ($Version -match '^v(\d+(\.\d+){1,3})') { $Matches[1] } else { '0.0' }
$iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw 'Inno Setup 6 is missing: winget install JRSoftware.InnoSetup' }
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$out = Join-Path $repo 'build-full\package'
$stage = Join-Path $out "files-$Arch"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory $stage | Out-Null
$x64 = Join-Path $repo 'build-full\Release'
if ($Arch -eq 'arm64') {
    $arm = Join-Path $repo 'build-arm64'
    Copy-Item "$arm\Release\mbox2usbw.exe" $stage
    Copy-Item "$arm\Release\mbox2fullasio.dll" "$stage\mbox2fullasio_arm64.dll"
    Copy-Item "$x64\mbox2fullasio.dll" "$stage\mbox2fullasio_x64.dll"
    Copy-Item "$arm\forward\mbox2fullasio.dll" $stage
} else {
    Copy-Item "$x64\mbox2usbw.exe", "$x64\mbox2fullasio.dll" $stage
}
Copy-Item (Join-Path $repo 'build-x86\Release\mbox2fullasio.dll') "$stage\mbox2fullasio_x86.dll"
Copy-Item (Join-Path $repo 'LICENSE') "$stage\LICENSE.txt"
& $iscc /Qp "/DVersion=$Version" "/DFileVersion=$numbers" "/DArch=$Arch" "/DStage=$stage" (Join-Path $PSScriptRoot 'setup.iss')
if ($LASTEXITCODE) { throw 'Inno Setup failed.' }
$name = "Mbox2-Setup-$Version-$Arch.exe"
"$((Get-FileHash "$out\$name" -Algorithm SHA256).Hash.ToLower())  $name" | Set-Content "$out\$name.sha256" -Encoding ascii
Get-ChildItem $out -File | ForEach-Object { "$($_.Name)  $($_.Length) bytes" }
