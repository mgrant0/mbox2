# Full-size Mbox 2 on Windows

Makes a full-size Digidesign Mbox 2 a standard Windows sound and MIDI device, for any program. Experimental.

**What works:** the main outputs, line/mic/instrument inputs 1 and 2, and both MIDI sockets, at 24-bit, 44.1 or 48 kHz.
**Built, but not tested with a real device:** [S/PDIF input](#recording-from-spdif).
**Tested only with test programs:** the 32-bit ASIO driver, and several ASIO programs at the same time. (One at a time, Ableton Live works.)
**Limits:** the Mbox 2 can't do more than 48 kHz. Very short dropouts are still possible, mostly while the PC is very busy.

**In a music program** (Ableton Live and so on), choose the ASIO driver "Mbox 2" and 44.1 or 48 kHz. Windows sound and MIDI keep working
meanwhile. Up to eight programs can use the ASIO driver at the same time, 64-bit or 32-bit. The Mbox 2 has one clock, so they
must all use the same sample rate: the first one decides.

## Before you start
- **Only the full-size Mbox 2** (the one with MIDI and S/PDIF sockets), with Avid's own firmware. Not the Mini, Micro or Pro.
- 64-bit Windows 11. See [what it has been tested with](TESTED.md). Nothing is written to the Mbox 2.
- **Save your work first.** This uses two signed drivers from other open-source projects:
  [usbipd-win](https://github.com/dorssel/usbipd-win) and [usbip-win2](https://github.com/vadimgrn/usbip-win2). The second has
  had bugs that crash Windows. The installer picks the version and the program the mode that avoid the known ones, but a blue
  screen remains possible.
- Pro Tools and Avid's own driver can't use the Mbox 2 while this is installed. There's no need to uninstall them.

## Install
[Download the installer or build it yourself](../../README.md#how-to-install-it). `x64` in its name is for Intel and AMD, `arm64` for ARM
PCs. **Nobody has tried the ARM one with a Mbox 2 yet.**
1. Plug in the Mbox 2, and close your music programs.
2. Run `Mbox2-Setup-....exe` and click Yes when Windows asks for administrator rights. It isn't signed, so Windows or your browser may
   warn about it.
3. If a window with text opens, it is installing one of the two drivers: accept their licence terms if asked.
4. In Windows' sound settings, choose **Speakers (Mbox 2)** and **Line (Mbox 2)**.

It starts when you sign in, and reconnects after unplugging or sleep. You can move the Mbox 2 to another USB socket: the first time in a new
one takes a few seconds longer.

**To update:** close your music programs and run the newer installer. You don't have to uninstall the old version first.

## 44.1 or 48 kHz
- **In Windows:** open Settings > System > Sound, click **Speakers (Mbox 2)** and choose the rate under **Format**. Do the same for
  **Line (Mbox 2)**. Use the same rate for both if you can: the Mbox 2 has one clock, so when they differ, one is converted.
- **In an ASIO program:** choose the rate in the program's own audio settings.

ASIO programs come first, then a device on the S/PDIF input, then Windows. If Windows' rate is a different one, its sound is converted and
keeps working. Sound that is already playing pauses for a moment when the Mbox 2 changes its rate.

## Recording from S/PDIF
- **In a Windows program:** record from **SPDIF Interface (Mbox 2)**. The input switches on when a program starts recording from it, and
  off about two seconds after it stops.
- **In an ASIO program:** inputs 3 and 4. Switch them on in the driver's menu (Hardware Setup in Live). While an ASIO program is open, this
  setting also decides for Windows, and it is the same for all ASIO programs; if it is off, Windows records silence from S/PDIF.

While the input is on, the whole Mbox 2 follows the clock of the device connected to it, so all sound stops for a moment when it switches
on or off. Set that device to 44.1 or 48 kHz. Don't connect the Mbox 2's own S/PDIF output to its input: that gives loud noise.

## If it doesn't work
- **It doesn't come back in another USB socket after a minute:** Windows ties the driver to the socket, and setting up the new one failed.
  Run the installer again with the Mbox 2 plugged in there.
- **It isn't there:** the reason is on the last lines of the log. Open it with
  ```powershell
  notepad $env:LOCALAPPDATA\Mbox2Usb\driver.log
  ```
- **Sound drops out:** lines with "closed after" in that log say how often the output ran dry and how much input was lost since the Mbox 2
  was opened. In a music program, try a larger buffer first. If it still happens, a larger safety margin can help, at the cost of as many
  milliseconds more delay. This sets 10 instead of 6 (20 at most); sign out and in again afterwards:
  ```powershell
  New-Item HKCU:\Software\Mbox2Usb -ErrorAction SilentlyContinue; Set-ItemProperty HKCU:\Software\Mbox2Usb SafetyMs 10 -Type DWord
  ```
- **WSL or a virtual machine is using the Mbox 2:** only one program can have it at a time.

## Uninstall
In Windows' settings, under Apps, uninstall **Mbox 2 Open Driver**. It gives the Mbox 2 back to its normal driver. It offers to remove
the two helper programs if they were installed along with this and nothing else seems to use them.
