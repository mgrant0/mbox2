# Using it

## Choosing the Mbox 2
- **In Windows:** choose **Speakers (Mbox 2)** and **Line (Mbox 2)** in the sound settings.
- **In a music program** (Ableton Live and so on): choose the ASIO driver **Mbox 2**. Windows sound and MIDI keep working meanwhile. Up to
  eight programs can use the ASIO driver at the same time, 64-bit or 32-bit. The Mbox 2 has one clock, so they must all use the same
  sample rate: the first one decides.
- **MIDI:** the Mbox 2's MIDI sockets are called **Mbox 2** in every program.

## 44.1 or 48 kHz
The Mbox 2 can't do more than 48 kHz.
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
