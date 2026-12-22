# Builds mbox2probe.exe next to this script with MinGW g++ (Strawberry Perl's is enough) and runs its self-test.
$ErrorActionPreference = 'Stop'
$gxx = (Get-Command g++ -ErrorAction SilentlyContinue).Source
if (-not $gxx) { $gxx = 'C:\Strawberry\c\bin\g++.exe' }
if (-not (Test-Path $gxx)) { throw 'g++ not found. Install Strawberry Perl or MSYS2, or build the .cpp files with Visual Studio.' }
$exe = Join-Path $PSScriptRoot 'mbox2probe.exe'
& $gxx -std=c++17 -O2 -D_WIN32_WINNT=0x0A00 -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Wall -Wextra -static -o $exe "$PSScriptRoot\main.cpp" "$PSScriptRoot\usb.cpp" -lsetupapi -lcfgmgr32
if ($LASTEXITCODE) { throw 'Build failed' }
& $exe selftest
exit $LASTEXITCODE
