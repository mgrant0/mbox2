<img width="2091" height="520" alt="digidesign-mbox-2" src="https://github.com/user-attachments/assets/67bf03da-0871-4319-bee7-fc42e4ed4838" />

# Mbox 2 on modern Windows

Makes a **full-size Digidesign Mbox 2** (the one with MIDI and S/PDIF sockets) work as a standard sound and MIDI device on
Windows 11, in any program. No Avid driver, no soldering, and the Mbox 2's firmware isn't touched.

**Status: experimental.**

| | |
|---|---|
| Playback, main outputs | Works, 24-bit, 44.1 or 48 kHz, in Windows and in ASIO programs |
| Recording, inputs 1 and 2 | Works, the same |
| MIDI in and out | Works |
| Connecting by itself at sign-in and after unplugging, sleep and hibernate | Works |
| Low delay in music programs (ASIO) | Works; tried in Ableton Live 12 (64-bit) for a short time. The 32-bit driver passed the tests here, but hasn't been tried in a music program |
| Several ASIO programs at a time | Works with test programs. Ableton Live works on its own, but hasn't been tried together with a second music program. They must all use the same sample rate |
| S/PDIF output | Works, same sound as the main outputs |
| S/PDIF input, in Windows and in ASIO programs | Built, but not tested with a real device yet |

**Every known function of the Mbox 2 is supported.** Still to be tried with the real equipment:
- [ ] S/PDIF input, with a digital source connected
- [ ] Windows on ARM

**Small dropouts:** very short ones can happen now and then, mostly while the PC is very busy. Other USB audio interfaces have them too: with
the same heavy load on the same PC, a Focusrite Scarlett Solo with Focusrite's own driver also dropped out a few times at a buffer of 128. In
that short test, neither lost anything at 256, so a larger buffer in your music program can help.
[The numbers](docs/mbox2-full/TESTED.md#next-to-a-focusrite-scarlett-solo).

**[What it has been tested with](docs/mbox2-full/TESTED.md)** lists the versions known to work. Please add yours.

**[ChatGPT/Codex's independent review](CODEX-ANALYSIS.md)** of the design and the code, from 23 December 2026.

## How to install it
**Read [the guide](docs/mbox2-full/INSTALL.md) first**: what you need, the risks, and how to uninstall.

### With the ready-made installer
There is no official release yet, only test builds, which GitHub makes for both Intel/AMD and ARM PCs. This is the newest one, from 24 December 2026:

1. Sign in to GitHub; it doesn't give these files to visitors.
2. Open **[the newest test build](https://github.com/mgrant0/mbox2/actions/runs/51570736387)** and scroll down to **Artifacts**.
3. Click the file that ends in **`x64.exe`** for an Intel or AMD PC, or in **`arm64.exe`** for an ARM PC.
4. Run it.

GitHub deletes test builds after about three months. If the files are gone, build it yourself.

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
cmake -S src/mbox2full -B build-x86 -A Win32
cmake --build build-x86 --config Release --target mbox2fullasio
powershell -ExecutionPolicy Bypass -File src/mbox2usb/package.ps1 -Version test
.\build-full\package\Mbox2-Setup-test-x64.exe
```

The `build-x86` lines make the ASIO driver for 32-bit programs. The last line starts the installer you built. For ARM, `.github/workflows/build.yml` shows the extra steps.

## How it works
A small program talks to the Mbox 2 through VirtualBox's signed USB driver
([usbipd-win](https://github.com/dorssel/usbipd-win)) and exposes it to Windows as a standard USB audio and MIDI device through a
signed virtual USB port ([usbip-win2](https://github.com/vadimgrn/usbip-win2)). Windows' own drivers do the rest. The code is in `src/mbox2usb`, on
the audio engine in `src/mbox2full`; technical notes are in [HANDOFF.md](docs/mbox2-full/HANDOFF.md),
and the tests in [regress](regress/README.md).

> **Got the Mbox 2 Mini?** Use the original project,
> [ItsMeATaco/mbox2-mini-open-firmware](https://github.com/ItsMeATaco/mbox2-mini-open-firmware). This repository started from it
> and still uses some of its code. **Don't use its firmware or installers on a full-size Mbox 2.**

**Credits:** the ASIO driver shell, log and test host in `src/asio`, and the ASIO driver in `src/mbox2full/asio`, come from or are
adapted from ItsMeATaco's [mbox2-mini-open-firmware](https://github.com/ItsMeATaco/mbox2-mini-open-firmware).  This driver was written
with the help of Claude Code.  Credit where credit is due, I could not have done this all by myself!

License: [GPL-3.0](LICENSE), like the original. Not affiliated with Avid or Digidesign; Mbox is a trademark of Avid Technology.
The ASIO interface headers come from Steinberg's ASIO SDK under its GPLv3 option; ASIO is a trademark of Steinberg Media
Technologies GmbH.
