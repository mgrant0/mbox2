# Build it from source

## Before you start
- **Only the full-size Mbox 2** is supported at this time (the one with MIDI and S/PDIF sockets pictured in the README.md), with Avid's own firmware. Not the Mini, Micro or Pro.
- 64-bit Windows 11, or Windows 10 version 1903 or later (Intel and AMD PCs only). **Windows 10 is new:** so far it has only been installed on one laptop.
- Nothing is written to the Mbox 2, this does not install any firmware in the Mbox 2.
- This installs two signed drivers from other open-source projects:
  [usbipd-win](https://github.com/dorssel/usbipd-win) and [usbip-win2](https://github.com/vadimgrn/usbip-win2). The second has
  had bugs that crash Windows. The installer picks the version and the program the mode that avoid the known ones, but a blue
  screen remains possible.
- Pro Tools and Avid's own driver can't use the Mbox 2 while this is installed. There's no need to uninstall them.

## 1. Get the tools
- Git
- Visual Studio 2022 or later with the C++ workload
- [Inno Setup](https://jrsoftware.org/isinfo.php) 6.7 or later

## 2. Build
In Visual Studio's **Developer PowerShell**:

```powershell
git clone https://github.com/mgrant0/mbox2.git
cd mbox2
cmake -S src/mbox2full -B build-full -A x64
cmake --build build-full --config Release
cmake -S src/mbox2full -B build-x86 -A Win32
cmake --build build-x86 --config Release --target mbox2fullasio
powershell -ExecutionPolicy Bypass -File src/mbox2usb/package.ps1 -Version test
```

This makes the installer, `Mbox2-Setup-test-x64.exe` in `build-full\package`. The `build-x86` lines make the ASIO driver for 32-bit programs.
For ARM, `.github/workflows/build.yml` shows the extra steps.

## 3. Installation
1. Close any open music programs.
2. Plug the Mbox 2 into a USB port.
3. Start the installer:
   ```powershell
   .\build-full\package\Mbox2-Setup-test-x64.exe
   ```
4. Click Yes when Windows asks for administrator rights.
5. If a window with text opens, it is installing one or both of the two drivers: accept their licence terms if asked.

## 4. Using It
1. If you want to use it directly with Windows, in the Windows' sound settings, choose **Speakers (Mbox 2)** as the output and/or **Line (Mbox 2)** as the input. Line is whatever is plugged into inputs 1 and 2, including microphones.
2. In a music program, I recommend the ASIO driver **Mbox 2**. Windows' built-in audio (WASAPI) also works, but has more latency.

**Next:** [more about using it](USING.md), with sample rates, S/PDIF and what to do if something doesn't work.

## Update
In the `mbox2` folder, run `git pull`, then the build commands from the first `cmake` on, and start the new installer. You don't have to
uninstall the old version first.

## Uninstall
In Windows' settings, under Apps, uninstall **Mbox 2 open source driver**. It gives the Mbox 2 back to its normal driver. It offers to remove
the two helper programs if they were installed along with this and nothing else seems to use them.
