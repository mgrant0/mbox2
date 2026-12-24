# What it has been tested with

Other versions may work too; nobody has told us yet. **Please add yours**, also if something didn't work.

| Windows | PC | Mbox 2 firmware | usbipd-win | usbip-win2 | This program | What was tried | Result | Who, when |
|---|---|---|---|---|---|---|---|---|
| 11 Pro 24H2 | Intel, x64 | 1.38 | 5.3.0 | 0.9.8.1 | `4cc76fe` | `regress/run.py --midi`; Ableton Live 12 with an earlier version | Works. Not tried: a device on the S/PDIF input | mgrant0, December 2026 |
| 11 Pro Insider, build 26320 | Lenovo ThinkPad X1 Carbon Gen 6, Intel USB | 1.38 | not noted | 0.9.8.1 | test build, 24 December | Playing, recording and ASIO with test programs, 15 minutes, mostly under heavy load; uninstalling | Works | mgrant0, December 2026 |
| 11 Home, build 26300 | Lenovo Yoga 9 15IMH5, Intel USB | 1.38 | not noted | 0.9.8.1 | test build, 24 December | Playing, recording and ASIO with test programs, 15 minutes, mostly under heavy load; uninstalling | Works; a few short dropouts under heavy load | mgrant0, December 2026 |

usbip-win2 before 0.9.8.1 can crash Windows. The installer refuses it.

## Stress tests on three PCs
On 24 December 2026, with silence playing, Windows recording and an ASIO test program at 48 kHz with a buffer of 128. Meanwhile network, disk,
memory and program starts kept the PC very busy, which makes Windows hold up the USB data. Each PC took turns of 90 seconds, three with each
length of USB transfer. The numbers are lost recording packets + lost playback transfers.

| PC | USB controller | 1 ms transfers (before `c1d3e42`) | 2 ms transfers (since) |
|---|---|---|---|
| Desktop, Core i7-5820K | ASMedia USB 3.1 | 147 + 159 | 0 + 0 |
| ThinkPad X1 Carbon Gen 6, Core i7-8550U | Intel USB 3.0 | 8 + 6 | 0 + 0 |
| Yoga 9 15IMH5, Core i9-10980HK | Intel USB 3.1 | 40 + 17 | 5 + 1 |

- Compare the two lengths on one PC, not the PCs: the pauses come irregularly.
- Only the desktop also ran `regress/stress.py` for 9 hours (2 ms transfers, a minute of heavy load every 20 minutes): no crash, no growth in
  memory, all MIDI intact, but about 2 short losses an hour outside the heavy load. Their cause isn't known yet.
- The laptops had about 9 minutes each. The load program isn't in this repository.
- The cause and the fix are in [HANDOFF.md](HANDOFF.md), under "Lost sound".

## Next to a Focusrite Scarlett Solo
On 24 December 2026, on the desktop above: a Scarlett Solo (4th Gen, Focusrite's ASIO driver) and the Mbox 2 (`b9f70ac`) playing at the same time at
48 kHz, under the same heavy load.

| Buffer | Scarlett: moments with a dropout | Mbox 2: lost packets |
|---|---|---|
| 128, no load, 45 s | 0 | 0 |
| 128, heavy load, 2 x 45 s | 5 | 3 |
| 256, heavy load, 2 x 45 s | 0 | 0 |

- This isn't a ranking: it's short, and the two are counted differently. The Scarlett's sound was checked through its loopback; the Mbox 2's
  losses are the ones its driver counted.
- At 128 the Scarlett reports a round trip of 14.5 ms and the Mbox 2 20.4 ms, so the Scarlett has less in reserve. At 256 both are about 26 ms.
- Just before, with the same load but without the Scarlett playing, the Mbox 2 lost 3 packets in one of two 45-second runs at 256.

## Add a line
1. Collect the versions. In PowerShell:
   ```powershell
   (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').DisplayVersion
   & "$env:ProgramFiles\usbipd-win\usbipd.exe" --version
   & "$env:ProgramFiles\USBip\usbip.exe" --version
   Select-String 'firmware' $env:LOCALAPPDATA\Mbox2Usb\driver.log | Select-Object -Last 1
   ```
   This program's version is in the installer's file name, and in Windows' settings under Apps.
2. Use the Mbox 2 for a while with your own programs, or run the [tests](../../regress/README.md).
3. On GitHub, open this page, click the pencil, add your line to the table and propose the change. That makes a pull request. Name the
   music programs you used, and say what didn't work.

A new line for the same PC is welcome when something in it changes, such as a new Windows version.
