# Install the ready-made driver

## Before you start
- **Only the full-size Mbox 2** is supported at this time (the one with MIDI and S/PDIF sockets pictured in the README.md), with Avid's own firmware. Not the Mini, Micro or Pro.
- 64-bit Windows 11, or Windows 10 version 1903 or later (Intel and AMD PCs only). **Windows 10 is new:** so far it has only been installed on one laptop.
- Nothing is written to the Mbox 2, this does not install any firmware in the Mbox 2.
- This installs two signed drivers from other open-source projects:
  [usbipd-win](https://github.com/dorssel/usbipd-win) and [usbip-win2](https://github.com/vadimgrn/usbip-win2). The second has
  had bugs that crash Windows. The installer picks the version and the program the mode that avoid the known ones, but a blue
  screen remains possible.
- Pro Tools and Avid's own driver can't use the Mbox 2 while this is installed. There's no need to uninstall them.

## 1. Download the installer
There is no official release yet, only test builds. This is the newest one, from 30 December 2026:

1. Sign in to GitHub; it doesn't give these files to visitors.
2. Open **[the newest test build](https://github.com/mgrant0/mbox2/actions/runs/52858648503)** and scroll down to **Artifacts**.
3. Download the file that ends in **`x64.exe`** for an Intel or AMD PC, or in **`arm64.exe`** for an ARM PC. **Nobody has tried the ARM one
   with a Mbox 2 yet.**

GitHub deletes test builds after about three months. If the files are gone, please [open an issue](https://github.com/mgrant0/mbox2/issues).

## 2. Installation
1. Close any open music programs.
2. Plug the Mbox 2 into a USB port.
3. Start the installer. It isn't signed yet, so your browser or Windows may warn about it or block it.
4. Click Yes when Windows asks for administrator rights.
5. If a window with text opens, it is installing one or both of the two drivers: accept their licence terms if asked.

## 3. Using It
1. If you want to use it directly with Windows, in the Windows' sound settings, choose **Speakers (Mbox 2)** as the output and/or **Line (Mbox 2)** as the input. Line is whatever is plugged into inputs 1 and 2, including microphones.
2. In a music program, I recommend the ASIO driver **Mbox 2**. Windows' built-in audio (WASAPI) also works, but has more latency.

**Next:** [more about using it](USING.md), with sample rates, S/PDIF and what to do if something doesn't work.

## Update
Close your music programs, then download and run the newest installer. You don't have to uninstall the old version first.

## Uninstall
In Windows' settings, under Apps, uninstall **Mbox 2 open source driver**. It gives the Mbox 2 back to its normal driver. It offers to remove
the two helper programs if they were installed along with this and nothing else seems to use them.
