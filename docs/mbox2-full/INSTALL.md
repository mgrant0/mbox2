# Full-size Mbox 2 on Windows

Makes a full-size Digidesign Mbox 2 a standard Windows sound and MIDI device, for any program. Experimental.

**What works:** the main outputs, line/mic/instrument inputs 1 and 2, and both MIDI sockets, at 24-bit, 48 kHz (44.1 too in ASIO programs).
**Untested:** S/PDIF input, as inputs 3 and 4 of the ASIO driver. Switch it on in the driver's menu (Hardware Setup in Live).
**What doesn't work yet:** ASIO in 32-bit programs. The Mbox 2 can't do more than 48 kHz.

**In a music program** (Ableton Live and so on), choose the ASIO driver "Mbox 2" and 44.1 or 48 kHz. Windows sound and MIDI keep working
meanwhile. One program at a time can use the ASIO driver.

## Before you start
- **Only the full-size Mbox 2** (the one with MIDI and S/PDIF sockets), with Avid's own firmware. Not the Mini, Micro or Pro.
- 64-bit Windows 11 on an Intel or AMD processor (tested on 24H2). Nothing is written to the Mbox 2.
- **Save your work first.** This uses two signed drivers from other open-source projects:
  [usbipd-win](https://github.com/dorssel/usbipd-win) and [usbip-win2](https://github.com/vadimgrn/usbip-win2). The second has
  had bugs that crash Windows. The installer picks the version and the program the mode that avoid the known ones, but a blue
  screen remains possible.
- Pro Tools and Avid's own driver can't use the Mbox 2 while this is installed.

## Install
1. Plug the Mbox 2 into the USB socket you want to keep using.
2. From an unpacked download: double-click `Install.cmd`. From the source code: open PowerShell in `src\mbox2usb` and run:
   ```powershell
   powershell -ExecutionPolicy Bypass -File install.ps1
   ```
3. Click Yes when Windows asks for administrator rights, and accept the licence terms of the two drivers if asked.
4. In Windows' sound settings, choose **Speakers (Mbox 2)** and **Line (Mbox 2)**.

It starts when you sign in, and reconnects after unplugging or sleep.

## If it doesn't work
- **It stopped after moving the Mbox 2 to another USB socket:** Windows ties the driver to the socket. Run the installer again.
- **It isn't there:** the reason is on the last lines of the log. Open it with
  ```powershell
  notepad $env:LOCALAPPDATA\Mbox2Usb\driver.log
  ```
- **WSL or a virtual machine is using the Mbox 2:** only one program can have it at a time.

## Uninstall
```powershell
powershell -ExecutionPolicy Bypass -File "C:\Program Files\Mbox2Usb\uninstall.ps1"
```
It gives the Mbox 2 back to its normal driver. It offers to remove the two helper programs if they were installed along with
this and nothing else seems to use them.
