# What it has been tested with

Other versions may work too; nobody has told us yet. **[Please tell us about yours](#tell-us-about-yours)**, also if something didn't work.

| Windows | PC | Mbox 2 firmware | usbipd-win | usbip-win2 | This program | What was tried | Result | Who, when |
|---|---|---|---|---|---|---|---|---|
| 11 Pro 24H2 | Intel, x64 | 1.38 | 5.3.0 | 0.9.8.1 | `4cc76fe` | `regress/run.py --midi`; Ableton Live 12 with an earlier version | Works | mgrant0, December 2026 |
| 11 Pro Insider, build 26320 | Lenovo ThinkPad X1 Carbon Gen 6, Intel USB | 1.38 | not noted | 0.9.8.1 | test build, 24 December | Playing, recording and ASIO with test programs, 15 minutes, mostly under heavy load; uninstalling. Version `cee4486`: [S/PDIF input](#spdif-input) | Works | mgrant0, December 2026 |
| 11 Home, build 26300 | Lenovo Yoga 9 15IMH5, Intel USB | 1.38 | not noted | 0.9.8.1 | test build, 24 December | Playing, recording and ASIO with test programs, 15 minutes, mostly under heavy load; uninstalling | Works; a few short dropouts under heavy load | mgrant0, December 2026 |
| 10 Pro 22H2, build 19045.3271 | Lenovo ThinkPad X121e (304579G) | 1.38 | not noted | not noted | test build of `ac9d091` | Installing, playing music, recording a microphone; sleep, another USB port, restarting. Not ASIO or MIDI | Works | mgrant0, December 2026 |

usbip-win2 before 0.9.8.1 can crash Windows. The installer refuses it.

## Two music programs at once
Ableton Live 12 and Guitar Rig 7 played through the Mbox 2 at the same time on the desktop, at 48 kHz with buffers of 256. The Mbox 2's outputs
were connected to its line inputs and recorded: for 37 seconds, Ableton's test tone had no gaps and every click of Guitar Rig's metronome came
on time. It was the same while Windows played and recorded too.

## S/PDIF input
Two music CDs in a Sony Blu-ray player, its coaxial digital output connected to the Mbox 2's S/PDIF input, on the ThinkPad X1 Carbon:

- **No sound was lost.** Two recordings of the same track were the same, sample for sample: for 92 seconds with one CD, and with the other for
  the 40 seconds that both recordings had in common.
- **Windows and ASIO recorded the same,** sample for sample, at the same time, in all four recordings of about 90 seconds.
- **The Mbox 2 followed the player's clock,** at 44.1 kHz.

A Popcorn Hour A-210 media player playing test files, its coaxial digital output connected to the Mbox 2's S/PDIF input, on the desktop, 30 December 2026:

- **Exact at 44.1 and 48 kHz.** WAV and FLAC files, 16-bit and 24-bit: every recorded sample was the file's.
- **No sound was lost in longer recordings:** 9 minutes at 44.1 kHz in an ASIO program, and 4 minutes at 48 kHz in Windows.
- **Windows found a changed rate by itself.** A recording that started at the wrong rate was right after about 1.1 seconds. When the player
  changed between two files, with a pause of about 5 seconds, the next file was exact from its start.
- **Pulling the S/PDIF cable out** gave silence, and after plugging it back in the sound was exact again, without doing anything else: four times
  out of four, twice in Windows and twice in an ASIO program. One of the four pulls made a very short, loud click (0.4 ms) in the recording.

## Small dropouts
Very short ones can happen now and then, mostly while the PC is very busy. Other USB audio interfaces have them too: with the same heavy load on
the same PC, a Focusrite Scarlett Solo with Focusrite's own driver also dropped out a few times at a buffer of 128. In that short test, neither
lost anything at 256, so a larger buffer in your music program can help.

### Under heavy load
Network, disk, memory and program starts kept each PC far busier than normal use, for 4.5 minutes. Meanwhile Windows played and recorded, and so
did an ASIO program with a buffer of 128, at 48 kHz. A packet is 1 ms of sound going in, or 2 ms going out.

| PC | Lost packets |
|---|---|
| Desktop, Core i7-5820K | 0 |
| ThinkPad X1 Carbon Gen 6, Core i7-8550U | 0 |
| Yoga 9 15IMH5, Core i9-10980HK | 6 |

### Overnight
On the desktop, 8.5 hours on 29 December 2026. Windows played and recorded without a break, while ASIO programs came and went at both rates, some
of them crashing on purpose, and MIDI notes went both ways. The PC was in normal use for the first half hour.

| What | Result |
|---|---|
| A tone out of the monitor outputs and back into input 1, 7.3 hours in 958 pieces | no skips |
| ASIO programs, 2640 runs with buffers from 64 to 1024 | nothing lost |
| Windows records | nothing lost |
| Windows plays (silence) | 19 short gaps, about 2 an hour; cause not known |
| MIDI, 984 checks of 2000 notes | all arrived |
| The program's memory, handles and threads | didn't grow |

The same again on 30 December 2026, 8.5 hours, with a version that no longer leaves gaps when the sample rate changes on a busy computer:

| What | Result |
|---|---|
| A tone out of the monitor outputs and back into input 1, 957 pieces | no skips |
| ASIO programs, 2638 runs | 169 runs were short of about 1 ms on the S/PDIF input, which had nothing connected to it; one was once late with the output |
| Windows records | nothing lost |
| Windows plays (silence) | 21 short gaps: no better than the night before |
| MIDI, 982 checks of 2000 notes | all arrived |
| The program's memory, handles and threads | didn't grow |

The same again on 31 December 2026, 8 hours, with a version that keeps 10 ms of Windows' sound in reserve:

| What | Result |
|---|---|
| Windows plays (silence) | no gaps. A Windows service that had kept two processor cores busy in the days before was also quiet by then, which may have helped |
| ASIO programs, 2469 runs | 7 runs had one short loss each, of a few ms; cause not known |
| A tone out of the monitor outputs and back into input 1, 899 pieces | 3 had a skip, at three of those 7 losses |
| Windows records | nothing lost |
| MIDI, 902 checks of 2000 notes | 3 checks lost notes: 1, 1 and 121 |
| The program's memory, handles and threads | didn't grow |

An earlier 9 hours, with a version from 23 December and a minute of heavy load every 20 minutes, had about 2 losses of 1 or 2 ms an hour outside
the load.

### Next to a Focusrite Scarlett Solo
A Scarlett Solo (4th Gen) and the Mbox 2 playing at the same time on the desktop, at 48 kHz:

| Buffer | Scarlett: moments with a dropout | Mbox 2: lost packets |
|---|---|---|
| 128, no load, 45 s | 0 | 0 |
| 128, heavy load, 90 s | 5 | 3 |
| 256, heavy load, 90 s | 0 | 0 |

This isn't a ranking: it's short, and the two are counted differently. At 128 the Scarlett also has less in reserve: it reports a round trip of
14.5 ms, the Mbox 2 20.4 ms. At 256 both are about 26 ms. In another 90 seconds of heavy load at 256, without the Scarlett playing, the Mbox 2
lost 3 packets.

All of this was measured on 23 and 24 December 2026. The technical background is in [HANDOFF.md](HANDOFF.md), under "Lost sound".

## Tell us about yours
1. Use the Mbox 2 for a while with your own programs, or run the [tests](../../regress/README.md).
2. Collect the versions. In PowerShell:
   ```powershell
   Get-CimInstance Win32_OperatingSystem | Format-List Caption, BuildNumber
   Get-CimInstance Win32_ComputerSystem | Format-List Manufacturer, Model
   & "$env:ProgramFiles\usbipd-win\usbipd.exe" --version
   & "$env:ProgramFiles\USBip\usbip.exe" --version
   Select-String 'firmware' $env:LOCALAPPDATA\Mbox2Usb\driver.log | Select-Object -Last 1 -ExpandProperty Line
   ```
3. **[Open an issue](https://github.com/mgrant0/mbox2/issues/new?title=Tested%20on%20my%20PC)** on GitHub (you need to be signed in) with:
   - what the commands printed. Leave out anything you'd rather not make public
   - this program's version: it's in the installer's file name, and in Windows' settings under Apps
   - what you tried: playing, recording, MIDI, S/PDIF, and which music programs, with their buffer size and sample rate
   - what worked and what didn't

We'll add it to the table. Please open a new issue when something changes on the same PC, such as a new Windows version.
