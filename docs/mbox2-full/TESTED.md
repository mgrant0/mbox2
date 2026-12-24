# What it has been tested with

Other versions may work too; nobody has told us yet. **Please add yours**, also if something didn't work.

| Windows | PC | Mbox 2 firmware | usbipd-win | usbip-win2 | This program | What was tried | Result | Who, when |
|---|---|---|---|---|---|---|---|---|
| 11 Pro 24H2 | Intel, x64 | 1.38 | 5.3.0 | 0.9.8.1 | `4cc76fe` | `regress/run.py --midi`; Ableton Live 12 with an earlier version | Works. Not tried: a device on the S/PDIF input | mgrant0, December 2026 |
| 11 Pro Insider, build 26320 | Lenovo ThinkPad X1 Carbon Gen 6, Intel USB | 1.38 | not noted | 0.9.8.1 | test build, 24 December | Playing, recording and ASIO with test programs, 15 minutes, mostly under heavy load; uninstalling | Works | mgrant0, December 2026 |
| 11 Home, build 26300 | Lenovo Yoga 9 15IMH5, Intel USB | 1.38 | not noted | 0.9.8.1 | test build, 24 December | Playing, recording and ASIO with test programs, 15 minutes, mostly under heavy load; uninstalling | Works; a few short dropouts under heavy load | mgrant0, December 2026 |

usbip-win2 before 0.9.8.1 can crash Windows. The installer refuses it.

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
