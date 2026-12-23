# Mbox 2 on modern Windows

Makes a **full-size Digidesign Mbox 2** (the one with MIDI and S/PDIF sockets) work as a standard sound and MIDI device on
Windows 11, in any program. No Avid driver, no soldering, and the Mbox 2's firmware isn't touched.

**Status: experimental.** It works on the author's PC; nobody else has tried it yet.

| | |
|---|---|
| Playback, main outputs | Works, 24-bit; 48 kHz in Windows, 44.1 or 48 kHz in ASIO programs |
| Recording, inputs 1 and 2 | Works, the same |
| MIDI in and out | Works |
| Connecting by itself at sign-in and after unplugging, sleep and hibernate | Works |
| Low delay in music programs (ASIO, 64-bit programs) | Works; tried in Ableton Live 12 for a short time |
| Windows on ARM | GitHub builds an installer; not tested with a Mbox 2 |
| S/PDIF output | Works, same sound as the main outputs |
| S/PDIF input, in ASIO programs | Built, but not tested with a real device yet |

## How to install it
**Read [the guide](docs/mbox2-full/INSTALL.md) first**: what you need, the risks, and how to uninstall.

### With the ready-made installer
There is no official release yet, only test builds that GitHub makes after every change:
1. Sign in to GitHub; it doesn't give these files to visitors.
2. Open the [list of builds](https://github.com/mgrant0/mbox2/actions/workflows/build.yml?query=branch%3Amain+is%3Asuccess) and click the
   newest one.
3. Under **Artifacts**, download the installer: `x64` in its name is for Intel and AMD, `arm64` for ARM PCs. Ignore `armtest`.
4. Run it.

The installer isn't signed yet, so your browser or Windows may warn about it or block it. If you'd rather not trust it, build it
yourself.

### Building it yourself
You need Git, Visual Studio 2022 or later with the C++ workload, and [Inno Setup](https://jrsoftware.org/isinfo.php) 6.7 or later. In
Visual Studio's **Developer PowerShell**:

```powershell
git clone https://github.com/mgrant0/mbox2.git
cd mbox2
cmake -S src/mbox2full -B build-full -A x64
cmake --build build-full --config Release
powershell -ExecutionPolicy Bypass -File src/mbox2usb/package.ps1 -Version test
.\build-full\package\Mbox2-Setup-test-x64.exe
```

The last line starts the installer you built. For ARM, `.github/workflows/build.yml` shows the extra steps.

## How it works
A small program talks to the Mbox 2 through VirtualBox's signed USB driver
([usbipd-win](https://github.com/dorssel/usbipd-win)) and shows Windows a standard USB audio and MIDI device through a signed virtual
USB port ([usbip-win2](https://github.com/vadimgrn/usbip-win2)). Windows' own drivers do the rest. The code is in `src/mbox2usb`, on
the audio engine in `src/mbox2full`; technical notes are in [HANDOFF.md](docs/mbox2-full/HANDOFF.md).

> **Got the Mbox 2 Mini?** Use the original project,
> [ItsMeATaco/mbox2-mini-open-firmware](https://github.com/ItsMeATaco/mbox2-mini-open-firmware). This repository started from it
> and still uses some of its code. **Don't use its firmware or installers on a full-size Mbox 2.**

**Credits:** the ASIO driver shell, log and test host in `src/asio`, and the ASIO driver in `src/mbox2full/asio`, come from or are
adapted from ItsMeATaco's [mbox2-mini-open-firmware](https://github.com/ItsMeATaco/mbox2-mini-open-firmware).

License: [GPL-3.0](LICENSE), like the original. Not affiliated with Avid or Digidesign; Mbox is a trademark of Avid Technology.
The ASIO interface headers come from Steinberg's ASIO SDK under its GPLv3 option; ASIO is a trademark of Steinberg Media
Technologies GmbH.
