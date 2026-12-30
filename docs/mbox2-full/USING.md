# Using it

## Using it in Windows
The Mbox 2 works like any other sound device, in every program: browsers, video calls, players, recorders. Open Settings > System > Sound:
- **Output:** choose **Speakers (Mbox 2)** to hear Windows' sound through it.
- **Input:** choose **Line (Mbox 2)** to use what is plugged into inputs 1 and 2, such as a microphone or an instrument. Input 1 is the left
  channel, input 2 the right one.

That makes them the default devices. Many programs also let you choose them in their own settings.

**MIDI:** the Mbox 2's MIDI sockets are called **Mbox 2** in every program.

## Using it in a music program
Choose the ASIO driver **Mbox 2** if the program (Ableton Live and so on) has ASIO. The advantage is less delay, which matters when you play
or sing and want to hear yourself through the program. Without ASIO, Windows sound works too, only with more delay.

Windows sound and MIDI keep working meanwhile. Up to eight programs can use the ASIO driver at the same time, 64-bit or 32-bit. The Mbox 2
has one clock, so they must all use the same sample rate: the first one decides.

## 44.1 or 48 kHz
The Mbox 2 can't do more than 48 kHz.
- **In Windows:** open Settings > System > Sound, click **Speakers (Mbox 2)** and choose the rate under **Format**. Do the same for
  **Line (Mbox 2)**. Use the same rate for both if you can: the Mbox 2 has one clock, so when they differ, one is converted.
- **In an ASIO program:** choose the rate in the program's own audio settings.

ASIO programs come first, then a device on the S/PDIF input, then Windows. If Windows' rate is a different one, its sound is converted and
keeps working. Sound that is already playing pauses for a moment when the Mbox 2 changes its rate.

## Recording from S/PDIF
The S/PDIF input is normally off. How it is switched on depends on whether an ASIO program is open:

- **Only Windows programs are open:** nothing to do. Record from **SPDIF Interface (Mbox 2)**; the input switches on when a program starts
  recording from it, and off about two seconds after it stops.
- **An ASIO program is open:** switch it on yourself with **S/PDIF input** in the ASIO driver's menu (Hardware Setup in Live). In ASIO
  programs it is inputs 3 and 4. The switch counts for everything: all ASIO programs, and Windows programs too. While it is off, a Windows
  program that records from S/PDIF gets silence.

While the input is on, the whole Mbox 2 follows the clock of the device connected to it, so all sound stops for a moment when it switches
on or off. Set that device to 44.1 or 48 kHz.
When only Windows programs are open, the driver needs about 1 second to notice that the device runs at the other rate, and the sound from
that second can't be used. So start recording a few seconds before you press play. In an ASIO program, set the program to the device's
rate yourself: otherwise the recording has the wrong pitch and speed.

Connecting the Mbox 2's own S/PDIF output to its S/PDIF input isn't recommended. With the input on, the Mbox 2 would be following its own
clock in a circle, which disturbs all its sound.

## If it doesn't work
- **The installer doesn't find the Mbox 2:** plug it straight into the PC, without a hub, and try another USB port and another cable. You can
  also install without it and plug it in later. It has to be the full-size Mbox 2.
- **It doesn't come back after a minute in another USB socket:** unplug it, wait 10 seconds and plug it in again. That makes the driver set
  up the socket once more. Only if that doesn't help either, run the installer again with the Mbox 2 plugged in there.
- **It isn't there:** the reason is on the last lines of the log. Open it with
  ```powershell
  notepad $env:LOCALAPPDATA\Mbox2Usb\driver.log
  ```
- **Sound drops out:** lines with "closed after" in that log say how often the output ran dry and how much input was lost since the Mbox 2
  was opened. In a music program, try a larger buffer first. If it still happens, a larger safety margin can help, at the cost of as many
  milliseconds more delay. To set 10 instead of 6 (20 at most), run this in PowerShell, then unplug the Mbox 2 and plug it in again:
  ```powershell
  New-Item HKCU:\Software\Mbox2Usb -ErrorAction SilentlyContinue; Set-ItemProperty HKCU:\Software\Mbox2Usb SafetyMs 10 -Type DWord
  ```
