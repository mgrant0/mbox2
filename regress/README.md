# Tests
Close your music programs, then, in the folder of this repository:

```powershell
python regress/run.py
```

It needs Python 3.9 or later, the [built programs](../docs/mbox2-full/BUILD.md), and the Mbox 2 connected by USB with the installed
program running. It takes about two to three minutes and is silent. Tests that need more are skipped unless you ask for them:

| Option | What it needs |
|---|---|
| `--midi Uno` | Another MIDI interface with both plugs in the Mbox 2's MIDI sockets. `Uno` is part of its name in Windows |
| `--loop-cable` | A cable from **Mon Out L** to line input 1, with that input's gain up. Plays a quiet tone |
| `--linux` | WSL with Ubuntu, `usbip` and `g++`. No Mbox 2 |
| `--no-device` | Nothing: leaves out everything that needs a Mbox 2 |

For the 32-bit tests, also build `asiotest` and `sharetest` in `build-x86`.

## Hours of use
```powershell
python regress/stress.py 4 --midi Uno --loop-cable
```

Plays, records, sends notes, and starts, stops and crashes ASIO programs at both rates for 4 hours. It fails if the program's memory, handles
or threads keep growing, or if sound or notes get lost. Leave the PC alone meanwhile. Leave out `--midi Uno` or `--loop-cable` without that cable.

The other files here are the single tests; each says at its top what it does.
