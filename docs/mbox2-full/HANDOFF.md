# Handoff: full-size Digidesign Mbox 2 on Windows (written 2026-12-22)

## Update, later on 2026-12-22 (overrides the text below where they differ)
- WinUSB can't run on this unit with Avid's firmware. Tried by an existing driver package (oem76.inf, "Open11R"):
  code 10, status C0000010 on every port. KMDF, which WinUSB is built on, refuses interfaces whose alternate
  settings have gaps (fxusbinterface.cpp in microsoft/Windows-Driver-Frameworks); these are 0, 2, 3. Other
  KMDF-based drivers probably hit the same check.
- Replacement: VBoxUSB, the signed WDM driver that usbipd-win installs. Switch (administrator):
  `usbipd bind --force --hardware-id 0dba:3000`; back: `usbipd unbind --hardware-id 0dba:3000`.
- Test program: `src/mbox2probe` (build.ps1 uses Strawberry Perl's g++). Run against the device on 1.38 without administrator
  rights, VBoxUSB bound:
  - The startup sequence works: reply 01 six times, then 02 (about 3 s). 48000 Hz is accepted.
  - IF4 = analog in (noise floor about -89 dBFS rms), big-endian. IF5 = digital silence, so presumably S/PDIF in.
  - IF2 and IF3 playback both stream without errors. Feedback is 10.14 little-endian every 4 ms, about 47.998; the
    first value or two after a start can be wrong. The owner heard IF2 in both ears of
    the headphones. Left and right are separate and the right way round.
    IF2 playback is big-endian (`mbox2probe order`, heard as the low tone). Still open: what IF3 is.
  - 60 s of IF2 out with IF4 and IF5 in: 60104 packets per stream, no errors.
  - Any three streams run together. The fourth is refused when its alternate setting is selected, probably because
    four 296-byte endpoints plus feedback and MIDI exceed the full-speed periodic budget (not confirmed). So 4 in /
    4 out at once isn't possible this way; plan 4 in / 2 out or 2 in / 4 out.
- Visual Studio Community 2026 with C++, CMake and Windows SDK 10.0.28000 is installed.
- ASIO driver: `src/mbox2full` (standalone CMake project, output in `build-full`). 2 analog in / 2 main out, 24-bit,
  48 kHz, buffers 64-2048. Reuses dll.cpp, log.cpp and asiotest.cpp from `src/asio` (asiotest.cpp gained 24-bit
  input) and usb.cpp from the probe. Install: `src/mbox2full/install.ps1`; log: %LOCALAPPDATA%/Mbox2FullAsio.
  Installed; the owner hears stereo from Ableton Live through it (2026-12-22). Recording in Live works too: the owner recorded a Yamaha reface CS on inputs 1 and 2 (2026-12-22). Round trip measured by cable (Mon Out L to line in 1): buffer + queue + 177 frames, the same on every start and again after a stall (Engine::Align). Windows audio is not done.
- S/PDIF, tested with a cable from the Mbox 2's S/PDIF out to its own S/PDIF in (2026-12-22):
  - S/PDIF out carries IF2, the main outputs, left and right the right way round. IF3 doesn't reach it; what IF3 feeds
    is unknown (the guess below is wrong).
  - IF5 is S/PDIF in. The clock source is the alternate setting of an input interface (4 or 5), the last one selected
    wins: 3 = own clock, S/PDIF in muted; 2 = follow S/PDIF in, or own clock if nothing is connected. Sample-rate
    requests (0 or 48000) after selecting change nothing.
  - On 2 a loop cable makes the clock follow itself: 40 to 49 frames/ms, the lock lost over and over, analog inputs
    disturbed too. So a loop can't show clean S/PDIF input; the last sample held at each loss matched the test tone.
  - The driver has S/PDIF in as inputs 3 and 4, off by default: ClockSource in HKCU (0 own, 1 S/PDIF), the driver's
    panel, or ASIO setClockSource. IF4 now runs on alternate 3 by default; the latency was measured on 2, not since.
  - Real source, 2026-12-24 (laptop, `cee4486`; two CDs in a Sony Blu-ray player, 44.1 kHz, 16-bit): locked at 44099.9 to 44100.0 Hz, no
    lost packets. Two takes of a track are bit-identical for 92 s, with the other CD for the 40 s they share (the player had started one
    of them 53 s later in the track). ASIO and Windows bit-identical in all four takes. Windows alone: it went from 48000 to 44100 by itself
    2.9 s after the input came on; until then the recording is unusable.
    Since 2026-12-29 it follows after about 0.5 s (`SettledRate`: four windows of 0.1 s that agree) and the next recording starts with the rate
    the last one had. With a source, 2026-12-30: 0.65 s
    from switching the input on to the second change of rate, sound right after 1.0 to 1.1 s.
  - Popcorn Hour A-210 (coaxial), 2026-12-30, installed version = 72c39f8: 44.1 and 48 kHz, 16 and 24-bit, WAV and FLAC exact against the files
    (ASIO compared by the top 16 bits, Windows by all 24). 560 s at 44.1 through ASIO and 240 s at 48 through Windows without a difference. The
    player's rate changing while Windows records: exact from the file's first samples. While an ASIO program records: every sample arrives, but
    the program keeps its rate, so pitch and speed are wrong until it is changed there. When stopped, the player goes on sending silence.
    Control: `http://PLAYER:8008/playback?arg0=start_aod&arg1=NAME&arg2=URL&arg3=show&arg4=disable`, `stop_aod`, `get_current_aod_info`.
    It needs a web server that supports ranges.
    Cable pulled and put back, 4 times at 48 kHz (2 Windows, 2 ASIO), 15 to 25 s out: the Mbox 2 holds the last sample or gives zeros, runs on
    its own clock (about 40 to 70 frames off by the end), and is exact again afterwards, no change of rate or lost packets. One pull gave 21
    frames at full scale. In ASIO about 0.1 s was wrong after plugging in. The software doesn't filter that.
- 44.1 kHz works on this unit (2026-12-23, `mbox2probe both --in 4 --alts 43 --start-rate 44100 --rates 03:44100,85:44100`, own clock):
  44.098 frames/ms in, feedback 44.097, no errors, noise as at 48 kHz; asking at startup or after selecting both do it, and it goes back
  to 48000. Playback at 44.1 was measured, not listened to. Higher rates: not supported (USB 1.1). In the driver since 2026-12-23:
  - The ASIO host's rate decides (`Shared::wanted`); `Bridge::ChangeRate` closes and reopens the engine, about 0.2 s. 2 s after the music
    program lets go, or if it crashed, it goes back to 48000. Windows' device always stays at 48 kHz: `resample.h` converts both ways
    (`resampletest`: errors 104 dB or more below the tone); during a change it gets silence.
  - MIDI goes on during a change since 2026-12-23: `Engine::Restart` stops only the audio (`midigap.py`: every note arrives, both ways).
    Before, the device was closed and opened again, and if a note came in meanwhile, MIDI input stayed dead until the next change.
    Open(), at start and after unplugging, may still have that. Open question: once in about 120 changes all USB transfers stopped 0.7 s
    after the change ("no USB transfers for 1 s") and the Mbox 2 reconnected by itself in 5 s; not reproduced, not seen in 84 changes
    the old way.
  - Real Mbox 2: 7 s each at 256 and 64 with Windows playing and recording, no dropouts; all 8 reface notes at the right pitch; 1000 MIDI
    notes each way at 44.1; 12 changes in 10 s; a killed host. Windows' streams reported no break in any of it.
  - Round trip at 44.1: 18.4 ms at 64, 27.1 at 256 (since 2026-12-24), calculated from the 48 kHz measurement. Live 12 (2026-12-23): the owner played,
    recorded and switched 48, 44.1, 48 with a video running; its pitch was normal.
- MIDI (IF6), built and tested on the sockets 2026-12-22, not yet tried in Ableton:
  - Format as in Linux ("Midiman"): groups of 3 data bytes + count; in 81 (interrupt), out 02 (bulk), one port each
    way. The device accepts output on 02. Bulk IN 82 refuses reads; Linux ignores it too.
  - The ASIO driver makes a Windows port "Mbox 2 MIDI" with the virtualMIDI driver already on the PC (from loopMIDI /
    rtpMIDI) while a DAW has it loaded, and the engine thread moves the bytes. Without virtualMIDI: audio only.
  - Tests: `mbox2probe midi [--send 1]` (device only), `miditest ports` (Windows side only), `miditest loop` (all, with
    asiotest or a DAW running and a cable from MIDI out to MIDI in).
  - Sockets, with an M-Audio Uno USB cable (`miditest in|out`) and audio running: every note and system exclusive
    message intact and in order each way; median delay in 2.6 ms, out 1.9 ms, the Uno included.
  - Name in Live 12: "loopMIDI Port (Port 3)", not "Mbox 2 MIDI". Windows puts all virtualMIDI ports on one device,
    and Live shows them as the first port's name plus a number (loopMIDI Port, one from rtpMIDI, then this
    one), so the number depends on which others exist. Programs using winmm names see "Mbox 2 MIDI".
    Giving the port its own manufacturer and product ids (virtualMIDICreatePortEx3) doesn't change that.
  - Live scans for MIDI ports 2 s before it loads the driver, and again about 4 s after a port appears while it is idle
    (tried twice), but it missed ports that appeared while it was loading. The driver therefore makes its port once
    the host's window has answered promptly for 8 s (OpenMidiWhenIdle in driver.cpp). Tested with audio on the
    device, not yet tried in Live.
  - Why no MIDI got through in Live (found 22 Dec 2026): a Windows bug, https://github.com/microsoft/MIDI/issues/1275 (open;
    fix expected first half of 2027, not stated whether 24H2 gets it). Windows MIDI Services treats all teVirtualMIDI ports
    (loopMIDI, rtpMIDI, ours) as one device, and once any program has one open, only ports that existed at that moment
    work. A later port is listed and accepts data, but passes nothing either way, with no error. It clears when every
    program closes its virtual ports, or midisrv restarts. Per the issue, creating or removing a port can also break
    handles other programs have open on other virtual ports (so our driver may disturb Tap/LK).
    Reproduced here without Live: holding the rtpMIDI port or a port of our own open kills a port made afterwards.
    Live opens the rtpMIDI port for its Tap control surface while loading, before our driver makes its port. With Tap/LK and
    that port switched off, 6 of 6 checks passed with Live running.
    So the port must exist before any program opens one, and stay: make it in a helper that starts at login, with the
    driver passing bytes to it. The 8 s idle wait in OpenMidiWhenIdle makes this worse, not better. A native virtual
    device needs Windows 11 25H2+ (Microsoft's docs), so not on this PC (24H2, build 26100.9711).
    Sockets, cable and driver work outside Live, also on the first start after a replug.
  - Windows side alone: about 5000 messages back unchanged, median 0.3 ms. Sends block for about 0.1 s each, up to 8
    times, in the first second or so after the port is created, and the first may be lost right after opening.
- The public repository is github.com/mgrant0/mbox2, started from a single commit; the owner's PC has the history before
  that on the local branch `history-backup`.

## Goal
Use the owner's full-size Mbox 2 (not a Mini) on Windows, mainly with Ableton Live. Ideally it would
behave like their Scarlett Solo (ASIO and Windows audio). The PC has Visual Studio.

## New direction: a virtual standard USB device (decided 2026-12-22)
Goal: an open-source release that works in every Windows program, not only ASIO hosts. No own kernel driver: `src/mbox2usb`
drives the real Mbox 2 through VBoxUSB and shows the computer a class-compliant USB device over USB/IP on 127.0.0.1;
usbip-win2 (signed, BSD-2) plugs that in, and Windows' own drivers do the rest. MIDI, playback and recording of analog inputs 1 and 2 work.
- Works, 2026-12-22, `mbox2usb.exe [--port 3241] [--loopback]`: `server.*` USB/IP 1.1.1 server, `device.h` descriptors (UAC1 +
  MIDIStreaming, full speed, "Mbox 2 MIDI"), `usbmidi.h` event packets, `bridge.*` the real Mbox 2. Build: target mbox2usb in the `src/mbox2full` CMake project
  (`build-full/Release/mbox2usb.exe`); its engine is used through `asio/midi_side.h`. The MIDI results below are from before playback.
- `linuxtest.py` (WSL as root, loopback, Linux's own snd-usb-audio): 3 x 3000 random messages incl. SysEx unchanged, 3 attach/
  detach rounds, 0.2 ms there and back. `wintest.py` (real Mbox 2, Uno cable, the script plays the USB/IP client): 4600 notes
  intact, in 2.6 ms, out 1.7 ms median (3.9 max outside the burst), and a 600 note burst paced without loss.
- Works on Windows 11 24H2 with usbip-win2 0.9.8.1 (2026-12-22; no restart was needed, drivers signed by Microsoft; Memory
  Integrity was off, so untested with it on). Device Manager shows its own "Mbox 2 MIDI" endpoint. `mmtest.py FROM TO` (WinMM):
  loopback 2000 notes + 1003 byte SysEx intact, 0.3-0.5 ms; real sockets through the Uno 2 x 1000 notes each way intact, in
  2.6-2.7 ms, out 1.6-1.7 ms median, 4 ms max. All of the real-socket runs with the rtpMIDI port held open, while a new
  teVirtualMIDI port was dead at the same moment: issue 1275 doesn't touch this device. MIDI In works in Live 12.4.17 (owner saw the scale on the track, Tap and LK on). MIDI Out from Live and hours of use: untried.
- Playback, 2026-12-22 (stereo, 24-bit, 48 kHz, test ID 1209:0002): Windows' isochronous transfers are the buffer and are only
  finished once the Mbox 2's clock has taken them, so Windows follows that clock and nothing is resampled. About 8 ms or more
  stayed queued. `--stats` prints it every second; `--high-speed` is an unused fallback; `--record FILE --ppm N` with --loopback.
  - Linux (`linuxplay.py`, loopback, both speeds): every frame in order at clocks of 0 and +-2000 ppm, buffers 10-100 ms.
  - Windows, loopback (`winplay pattern`, `patterncheck.py`): exclusive mode, 5 s bit for bit intact, "Speakers (Mbox 2)".
  - Windows, real Mbox 2 (`winplay tone`, shared mode): 6 s and 8 s, 0 gaps; during the second, 1000 notes each way intact (Uno,
    in 2.9 ms, out 2.3 ms median). The owner heard the tone in the headphones. No blue screen in these few starts/stops.
  - Untried: hours of use, sleep, unplugging, Live, Memory Integrity on, total latency.
- Recording, 2026-12-22 (IF4, analog 1 and 2, stereo, 24-bit, 48 kHz; the test ID is now 1209:0003): the Mbox 2's clock fills
  the computer's transfers, 1 ms per packet; up to 20 ms is kept while none waits, more counts as a gap.
  - Linux (`linuxrec.py`, both speeds, clocks 0 and +-2000 ppm, alone and while playing): no frame missing.
  - Windows, loopback (`winrec count`): 5 s and 7 s bit for bit intact, also with `winplay pattern` at the same time.
  - Windows, real Mbox 2 (`winrec level`): 5 s and 9 s without a break, the second with a tone the owner heard and 1000 MIDI notes
    each way. Noise with nothing playing: about -94 dBFS rms. The owner then played into both inputs: 4 x 5 s, no breaks, peaks
    up to -7 dBFS on 1 and 0 dBFS on 2 (clipped once, gain too high). Nobody has listened to a recording yet.
  - Windows numbers the name ("Speakers (2- Mbox 2)") when the ID changes between versions, because it remembers the earlier device.
    Removing those entries (`pnputil /remove-device`, endpoints first) made it "Speakers (Mbox 2)" again; a fixed ID avoids it.
  - S/PDIF in is a second recording device since 2026-12-23 (interface 4, endpoint 84, "SPDIF Interface (Mbox 2)"). `Bridge::WatchMode`
    switches the Mbox 2 to S/PDIF while the computer records from it, unless an ASIO driver is connected: then that decides, and Windows
    gets silence if it is off there. If the source measures as the other rate (within 1%) for 2 s, the Mbox 2 is set to that rate and
    Windows' audio converted. A real source and that change of rate worked on 2026-12-24. Checked: `linuxrec.py` at both speeds; `winrec count` on
    both devices at once, bit for bit; real Mbox 2 with the loop cable: on and off by itself, ASIO at 44.1 with and without S/PDIF
    meanwhile, no breaks. Adding the interface made Windows create a new "Speakers (Mbox 2)" entry once; the default moved along.
- Tests are in `regress/` since 2026-12-23 (all `.py` files named here); `regress/run.py` runs them, `regress/stress.py` is for hours.
- driver.log becomes driver.old.log at 2 MB.
- The build workflow's `link` job puts the newest good build of main into INSTALL.md, as a commit of its own: pull before pushing. After the
  first release, link to releases/latest instead and remove the job. It also runs on the 3rd of every month, because GitHub deletes the installers after 90 days.
- INSTALL.md and BUILD.md are each complete on purpose, so readers don't jump between pages: change shared parts (risks, install steps,
  uninstall) in both. What comes after installing is in USING.md.
- After an outside review, 2026-12-23:
  - Replies to the virtual USB port go out on a thread of their own (`Server::Write`). Before, a port that stopped reading stopped the
    Mbox 2's audio for good. Now the connection ends after 3 s without progress, and `--auto` connects again. `stalltest.py` checks it.
    In Windows shutdown() doesn't end a recv() that is waiting, hence `CancelIoEx`.
  - A failed MIDI transfer: Windows then refuses the endpoint until it is cleared (`Device::Clear`). The engine aborts the rest, clears it
    and goes on, for as long as it takes; before, MIDI ended after 20 errors. Checked with a build that broke it twice a second.
  - ASIO programs and Windows are summed first and limited once; a driver that can't get the lock while connecting is refused; the
    order of keep_midi_ and quit_; WSACleanup. `sharetest` checks the first two.
  - Known, not done: less allocating on the audio thread; several Windows users at once.
  - Since 2026-12-29: `Bridge::CheckRate` logs a WARNING if the measured rate stays more than 1% off the one asked for (own clock only). The
    installer binds the Mbox 2 last, not first, so an aborted install leaves it as it was, and `SharedBefore` (HKLM SOFTWARE\Mbox2Usb: 0, 1 or
    2 = forced) makes uninstalling give back an earlier usbipd binding. An update that is cancelled or fails puts the ASIO drivers of the
    version before back and starts its program again (`DeinitializeSetup`). Uninstalling renames an ASIO driver that a music program still has
    loaded: under its own name its deletion waited for a restart, and until then Setup refused to install again. All tried on the owner's PC,
    with the driver loaded in another program: an update stopped by a locked file, uninstalling, sharing it plainly, installing, uninstalling
    (shared plainly again), installing.
  - `Share::WaitForOutput` slept past its deadline: 0.3 ms usually, 0.55 once in 100, 1.1 at worst on an idle PC, with 1 ms kept for that.
    Since 2026-12-29 it doesn't sleep in the last 0.8 ms: 0.00, 0.04 to 0.10 and 0.64 (`sharetest deadline`).
- 44.1 kHz for Windows' streams, 2026-12-23: each format has both rates, set per endpoint (class request SET_CUR). `Bridge::WindowsRate`
  picks the Mbox 2's: it changes only if no open stream wants the rate it has, and playback counts more than recording. Streams at the
  other rate go through a `Converter`. The last rate is kept (HKCU WindowsRate) for the next start. A change takes about 0.1 s; playback
  that is just starting is held for it (`Server::Idle(false)`), other streams get silence.
  - Checked: Linux at both rates and speeds (`RATE=44100 linuxrec.py`, `linuxplay.py`); Windows in loopback, bit for bit in exclusive mode,
    three streams at different rates at once; real Mbox 2: 44.1 alone, 44.1 playback during a 48 recording (no change), during ASIO at 48,
    then S/PDIF, no breaks. Untried: which rate Windows picks for a new device.
- Automatic mode, 2026-12-22 (`auto.*`, `mbox2usb --auto`, `--stop`; installed as `mbox2usbw.exe`, the same without a window): Windows'
  notice of a USB device (CM_Register_Notification) starts it. It attaches with usbip.exe,
  and detaches its own port when the Mbox 2 is gone, on --stop and before sleep. Retries after a failure: 5 s, doubling up to 60 s.
  Settings and log are now under `Mbox2Usb`, not `Mbox2FullAsio`.
  - No polling for plugging and unplugging since 2026-12-24: the main loop sleeps until Windows reports the real Mbox 2 (coming or
    going; the virtual one is ignored, or a failed try would start the next at once), or the engine or the server reports a loss. After
    a notice it looks 3 more times, 1 s apart. If Windows refuses the notices, it looks every 15 s. Still timed: the retries, and
    `Bridge::WatchMode`, 4 times a second while connected (sample rate wishes, crashed ASIO programs).
    Checked with the real Mbox 2: three moves between sockets, two of them new, back 3 to 10 s after plugging in. Hibernate: connected
    3 s after Windows reported the Mbox 2, which it did only 27 s after waking. Not repeated with this version: S3 sleep.
  - Checked: waits while another program has the Mbox 2, refuses a second copy, stops within 0.2 s.
  - Rehearsed with `--auto --loopback --drop 6 --port 3242`: 6 attaches, 5 forced losses (4 with streams open), no crash. Its stand-in
    clock ticks about every 16 ms, so gaps in its log mean nothing.
  - Real Mbox 2, installed copy: unplugged and back in the same socket, found at once, connected about 3 s later (its own startup).
    S3 sleep: detached about 2 s before, connected about 6 s after waking. Hibernate (boot type 2): connected about 11 s after
    waking. Playback and recording without gaps after all three; the owner heard the test tone after sleep and hibernate.
  - First real restart failed: the program started at sign-in, before Explorer, but VBoxUSB had failed 11 s earlier (code 37, status
    C0000034, System event 219). It needs `\Device\VBoxUSBMon`, which only appears when usbipd's service starts VBoxUSBMon, after
    Windows has set up USB. So with the Mbox 2 plugged in this can happen at any full start; not after sleep or hibernate.
    Fix: `--repair`, run at every start as SYSTEM by the task "Mbox 2 Open Driver startup", waits for VBoxUSBMon and restarts the
    device (DICS_PROPCHANGE). By the installer it took about 1 s. A normal user can't see that task ("access denied").
  - Second real restart, with the fix: VBoxUSB failed again at boot, was repaired, and the Mbox 2 was connected 11 s after Explorer
    started; the owner saw it appear.
  - Not yet: shutting down with fast startup, hours of use, Memory Integrity on.
- `src/mbox2usb/install.ps1`, `uninstall.ps1`, guide `docs/mbox2-full/INSTALL.md`. Full round on the owner's PC, 2026-12-22: uninstall
  (program, both tasks, log gone; Mbox 2 back on its earlier driver), then install including the bind, 26 s, all working. Their
  windows close by themselves unless something failed. Untested: the winget downloads (a PC without the helpers), and the new part
  of uninstall.ps1 that offers to remove a helper. Windows records no dependencies, so it offers that only if install.ps1 installed
  the helper (HKLM\Software\Mbox2Usb) and no other device is shared (usbipd) or connected (usbip-win2) through it.
  usbipd's bind belongs to the USB socket, because the Mbox 2 has no serial number. Since 2026-12-24 the program sets up a new socket by
  itself: `--auto` starts the task "Mbox 2 Open Driver socket", which runs `--set-up-socket` as SYSTEM and binds the Mbox 2 where it is
  now. Every user may start that task, not change it. On the owner's PC, new socket: connected 6 s after it was noticed, no prompt.
- Installer since 2026-12-23: `src/mbox2usb/setup.iss` (Inno Setup) replaces install.ps1, uninstall.ps1 and the zip; the browser called
  the zip dangerous, reason unknown. `package.ps1 -Arch x64|arm64` builds it; `.github/workflows/build.yml` runs that on every push (kept
  under Actions) and for a tag `v*` makes a DRAFT release. Don't publish one while the device uses 1209:0003: pid.codes only allows that
  ID for private tests. Nothing is signed.
  - Full round on the owner's PC with /SILENT: install 15 s, uninstall leaves nothing, install, install over it. Then Windows sound, ASIO
    and 500 MIDI notes each way fine. Untried: winget getting the helpers, the offer to remove them, the wizard's pages by hand,
    replacing the ASIO driver while a program has it loaded (it is renamed first).
  - Without the Mbox 2, 2026-12-29: the wizard by hand with it unplugged, "Install without it", then plugged in: bound and connected 5 s
    later. Uninstalling unbound all six sockets it had been used in and left another device's binding alone.
  - ARM: the registry has one ASIO driver for ARM and emulated Intel programs, so mbox2fullasio.dll there is a pure forwarder to
    mbox2fullasio_arm64.dll and _x64.dll (src/mbox2full/CMakeLists.txt). Built and load-tested only on GitHub.
- The first ASIO driver was uninstalled from the owner's PC on 2026-12-22, at the owner's request.
- By hand: start `mbox2usb.exe`, then `& "C:\Program Files\USBip\usbip.exe" -t 3241 attach -r 127.0.0.1 -b 1-1 --once
  --receive-mode low-latency`; to end, `usbip.exe detach -a` (all USB/IP devices) first, then stop mbox2usb.
- usbip-win2 0.9.8.1 (`winget install vadimgrn.usbip-win2`) has a confirmed blue screen (PFN_LIST_CORRUPT 4E/9A, issue 209)
  in its default receive mode, fixed after that release. ALWAYS attach with `--receive-mode low-latency`, which its author
  confirms avoids it. Winget's other version, 0.9.7.8, has a memory corruption bug: don't use it.
- ASIO driver "Mbox 2" (rewritten 2026-12-22; overrides the ASIO notes above): mbox2usb has the Mbox 2, and the driver swaps audio with it through
  shared memory (`asio/shared.h`, `asio/link.*`, `src/mbox2usb/share.*`). 2 in / 2 out, 48 and 44.1 kHz, buffers 64-2048 in steps of 64. Its output is
  mixed with Windows'.
  - Several programs since 2026-12-23: up to 8, each with a `SharedClient` (output ring, tick event, claim mutex). One rate for all: a
    driver refuses another rate while others are connected (canSampleRate, and Link::Claim under a lock). S/PDIF on or off is one setting
    for all: the program follows the driver that connected last, the others lose their session and ask their host for a reset.
    Checked: `sharetest` (four at once, one stalling, one leaving, every sample right; `sharetest together` runs only that and the rules
    above); real Mbox 2: three at 48 kHz with buffers 64, 128 and 256, 32- and 64-bit, one killed, Windows recording, no dropouts; two at
    44.1. Real music programs, 2026-12-29: Ableton Live 12 and Guitar Rig 7 at 48 kHz, buffers 256. Live was set to 44.1 and took 48 by
    itself, with its rate setting greyed out. By loop cable, 37 s: Live's test tone without a skip, all 75 clicks of Guitar Rig's
    metronome on time; again with Windows playing at 44.1 and recording. Untried: whether hosts obey that reset request after another one
    changes S/PDIF.
  - With a loop cable, Guitar Rig howls: it plays its input. Keep the way back quieter than the way out (monitor volume at a quarter).
  - 32-bit programs, 2026-12-23: the same driver built as Win32 (`build-x86`, installed as mbox2fullasio_x86.dll, registered in the 32-bit
    registry). The program stays 64-bit; `shared.h` asserts the common layout. Checked: `sharetest` as 32-bit, and 32-bit `asiotest` on the
    real Mbox 2 at 44.1/256, 48/64 and 44.1/64 without a dropout. Untried in a real 32-bit music program.
  - S/PDIF in is inputs 3 and 4 since 2026-12-23, off by default: Hardware Setup, or ASIO clock source 1. The Mbox 2 then follows that
    device's clock; the menu shows the rate it really runs at. Worked with a real source on 2026-12-24. Checked: `sharetest`
    (inputs 3 and 4 belong to the same frames as 1 and 2), and switching on and off on the Mbox 2 with a loop cable, Windows playing. The
    loop gives an unsteady clock (47662 Hz) and full-scale bursts on inputs 3 and 4, as before; afterwards 48 kHz was clean again.
  - Reported round trip since 2026-12-24: 17.7 ms at 64, 20.4 at 128, 25.7 at 256 (5 ms more than before, for the reasons below). Calculated from
    the old cable measurement, NOT measured with a cable since. HKCU\Software\Mbox2Usb AheadFrames changes the reserve.
  - `sharetest` (no Mbox 2 needed): every sample at exactly that delay, also after a 200 ms stall. Real Mbox 2: 32 s at 64-256 with
    up to 60% load, together with Windows playback and recording: no dropouts; 1000 MIDI notes each way during ASIO intact. asiotest's
    "late" callbacks at 64 are normal: the Mbox 2 sends every 1 ms, and a buffer lasts 1.33 ms.
  - The output is put a whole buffer ahead (Link::Ahead). With 64 frames less, a host busy for 1.8 of 2.7 ms at 128 dropped out in 3 of
    10 sharetest runs; now in 0 of 10.
  - Live 12, 2026-12-23, with that smaller reserve, at 256: plays along with a video, and records and plays back the reface CS. In 18.5
    minutes 97 dropouts, all because Live was late (longest turn 14.9 ms, a buffer lasts 5.3), none in the last 7 minutes or
    so. Cause unknown; the log now lists when they happen, with the longest turn. With the new version the owner says it
    works well: 1 minute at 256, 1.5 at 64 (picked in the menu; Live switched by itself), 4.5 at 256: no dropouts but one as Live closed.
  - The control panel (Live: Hardware Setup) is a menu of buffer sizes; picking one asks the host for a reset.
  - `notes.py` plays the reface CS over USB and checks asiotest's recording: all 8 notes on both inputs at 64 and 256.
    `sharewatch.py` watches a running session from outside and tells which side is late.
  - Losing the Mbox 2 makes the driver ask the host for a reset. Untried: hours of use, uninstall.ps1 with the driver.
- Lost sound, found and mostly fixed on 2026-12-24:
  - Cause: Windows sometimes holds up USB completions for 5 to 15 ms. Traces (WPR) show two reasons: VBoxUSB releasing the memory of finished
    transfers, and network work on the same processor. Windows gives the USB hardware only about 5 transfers at a time, however many are
    queued (inferred: with 1 ms transfers, lost packets = length of the pause in ms - 5, with 14 to 17 waiting; no documentation found).
  - VBoxUSB reports the packets that missed their turn as OK: input keeps the length asked for (296, not a multiple of 6) and the buffer isn't
    written; output has the transfer's length 0. Output lost this way wasn't counted before.
  - Fix: 2 ms per transfer (HKCU\Software\Mbox2Usb TransferMs, 1 to 4) and SafetyMs 6 instead of 3. With 4 ms no packet was lost either, but
    programs with small buffers couldn't keep up, as several buffers come at once.
  - Heavy load (network, disk, memory, starting programs), lost packets in + transfers out: this PC 147+159 with 1 ms, 0 with 2 ms; ThinkPad X1
    Carbon 8+6 and 0; Yoga 9i 40+17 and 5+1, those within 0.1 s of three pauses of 8 to 11 ms.
  - After a pause many turns come at once, faster than an ASIO program can answer, so it was late although the USB side lost nothing. Now
    `Share::Turn` waits for programs that kept up so far, until `Engine::deadline()`: what the queue has left, minus 3 ms. Real Mbox 2, a test
    build that stops 5 or 6 ms twice a second, heavy load, buffers 64, 128 and 256 together, 2 minutes each: 27 times late and 47 buffers
    skipped without the waiting, 0 and 0 with it. `sharetest pauses 0` and `pauses 1` show the same without a Mbox 2.
  - Other USB drivers, from their source (none tried): libusbK and UsbDk select the configuration through KMDF like WinUSB, so the same check
    should stop them (see `src/mbox2probe/usb.h`). libusb-win32's `libusb0.sys` is plain WDM, but sends packets of one fixed size and its
    `transfer.c` returns only a total length, while the Mbox 2's packets vary at 44.1 kHz.
  - Open: a pause above about 10 ms still loses sound. Before that waiting, in 9 hours of `stress.py` with a minute of heavy load every 20 minutes: about 2
    short losses an hour outside the load, cause not established. No crash, nothing growing, all MIDI intact.
    8.5 hours on 2026-12-29 (9db1c1d, no added load, `--loop-cable`): ASIO, recording, MIDI and the tone without a loss. Windows playback had 19
    gaps in `play_stats`; winplay saw 27 late turns in 17 of 50 pieces.
    A cause, found 2026-12-30: `ChangeMode`'s thread that keeps Windows' streams going had normal priority. When it was late it caught up at once and
    took more than the 7.7 to 20 ms Windows has waiting. Not proven for that night, as gaps weren't timed. 40 s of constant rate changes, playing
    silence: with 12 busy processes on 12 threads 4355 gaps before, 0 with the fix; with 6 busy processes 1 and 0. Steady playback showed none
    with load on the processor, disk or local network. A pause of 10 ms in the engine's thread does cause one, but ASIO loses sound then too.
    8.5 hours on 2026-12-30 with the fix (72c39f8): still 21 gaps in `play_stats` (28 late turns in 19 of 50 pieces), so those of the nights have
    another cause. winplay now prints the time of each, to compare with `driver.log`. The tone, recording and MIDI were without a loss. 169 of 2638
    ASIO runs reported 1 ms of input lost, none the night before. With each one logged,
    it was the S/PDIF input, one frame short (`Engine::Block`, 378 of 384 bytes) in the first half second after a change to 48 kHz: 3 times in
    about 9 minutes of steady sound and 14 starts, never the analog inputs, never later, no cable in the S/PDIF input. Why not the night before isn't
    known. One run had the output late once and 4 ms of input lost.
    What the gaps look like, 2026-12-31, each one logged (2.5 hours, 3 gaps): Windows has two transfers of 10 ms, skips a turn, and sends the next
    one 0.3 to 0.4 ms after the reply to the last, so 0.3 to 0.4 ms of silence. At one of them winplay was asked late at the same millisecond. Why Windows skips
    a turn isn't known; load on the processor alone didn't do it. Replying 5 ms before a transfer ends wasn't enough: 2 more in 3.3 hours.
    With 10 ms, after a skipped turn Windows can stay one transfer short until the stream closes (three times in 3 hours, each until winplay ended),
    so a fixed reserve helps only once. (That run's own log slowed the program down, so its losses in ASIO say nothing.) Acting on it:
    `Server::Early` replies 10 ms before the end, but at most half of what the computer had sent at once: more broke Linux with a 10 ms buffer at
    44.1 kHz. If it stays short for 200 ms, that much earlier, and Windows sends more at once. Windows' sound is about 10 ms later for it, ASIO isn't.
    The thread that receives the transfers now has the highest priority like the others; no proof that it mattered.
    `skiptest.py`: silence with turns skipped 31 to 34 ms before, 0 now; one transfer short and 14 ms late 13 times, 282 ms before, 0 now.
    `driver.log` says at each disconnect how close it came ("Windows' sound came late but in time").
- Stuck transfers and the cause of the long pauses, 2027-01-01 (traces with WPR while `stress.py` ran):
  - Twice in 3.5 hours all sound stopped for 2048 ms after a pause. That is one round of the USB frame counter, so most likely a transfer just missed
    its turn and waited for the next round. `Engine::Recover` now takes all audio transfers back and starts again: after 25 ms without the end of
    any, or 14 ms if only one pipe is quiet. Tested by forcing it every second with two ASIO programs, Windows playback and MIDI: under 2 ms each, no note
    lost, no program disconnected. Freezing the program for 9 to 60 ms (170 times) never caused the real thing.
  - Cause of the longest pauses (12 to 30 ms, one each 5 to 10 minutes on a bad afternoon): VBoxUSB maps every transfer's buffer and calls
    `MmUnlockPages` in the completion. Windows collects such released addresses, of all programs, in a list. After its next full TLB flush whoever
    makes every 256th release clears the whole list, which takes longer the longer ago that flush was. If that is VBoxUSB, USB completions wait.
    Our transfers were about a third of the releases.
  - Second cause: network work on the processor of the USB interrupt, mostly the firewall's checks (`NETIO.SYS`), up to 8 ms at a time.
  - Didn't help: user-mode actions meant to cause that flush (write-combined memory, 1 to 64 MB taken and returned, large requests, large locked
    buffers, threads, programs, mapped and temporary files). TransferMs 4 with SafetyMs 12 (20 ms queued): 4 losses in 36 minutes, against
    about 9 in the hour before; pauses still up to 42 ms. Buffers of 64 work with it, though.
- Blocked virtual port, 2026-12-31: at a start of Windows the first connection was cut after 0.2 s (why isn't known), in the middle of Windows
  reading the device. That left `USB\VID_0000&PID_0000` with code 43 on port 1 of the virtual hub. usbip then said "in use" for each new device on port 1, and
  Windows added none: ASIO worked, Windows' sound was gone. Connecting again didn't help, nor did removing the dead device. DON'T restart the
  virtual controller (`ROOT\USB\0000`): its hub then fails with code 38 until the computer restarts. What works: another device on port 1, so the Mbox 2
  gets port 2. `auto.cpp` does that by itself if Windows hasn't added the device after 15 s (`AddPlaceholder`, TCP ports 3242 to 3244).
- Issue 1 (nepnep45), 2026-12-31: Windows 11 build 26300.10251, laptop PHN16-71, Intel USB controller 8086:7A60, rejects a Mbox 2 with the same
  firmware 1.38 before any driver is involved. USBHUB3 events: 75 (device descriptor invalid) three times, then 176 with codes 57, 61, 87, 88, 100 and 74
  (configuration descriptor invalid). Not better through a hub. A Windows 10 21H2 PC recognises the same unit.
  The codes, from the checks in build 26100's usbhub3.sys (assumed to be numbered the same in 26300): 57 fewer bytes received than (bNumInterfaces + 1) * 9,
  61 fewer than wTotalLength, 87 and 88 a descriptor longer than what is left, 100 the same for an interface descriptor. If the bytes that came are right, 9 to 71 of the
  646 arrived. So the data is cut short; it isn't Windows being strict. Why isn't known (cable, power, the laptop's USB controller).
  Microsoft-Windows-USB-UCX can't show the bytes: on 24H2 it logs only headers, also with PartialDataBusTrace alone.
- USB ID: 1209:DB02 requested on 2026-12-23, https://github.com/pidcodes/pidcodes.github.com/pull/1487. Use it only once that is merged:
  `device.h`, `auto.cpp` (VirtualPresent) and `linuxtest.py`. Windows then makes new sound device entries.
- Before a release: a USB ID of our own (1209:0003 is a pid.codes test ID; theirs are free for open source), GPL-3 like
  the Mini project whose code is reused, .gitignore entries, an install script (winget: dorssel.usbipd-win, usbip-win2).
- Firmware is the fallback only; the owner has no spare unit.

## Direction
Favoured: keep Avid's firmware (1.38) and write a user-mode ASIO driver on Microsoft's WinUSB. No
flashing, no kernel code. Windows system audio would then need a virtual cable or Voicemeeter.
Fallback: new firmware based on this repo (standard USB audio; needs wired recovery set up first).
The owner had not yet said "go" to writing the test program; ask.

## Safety
- The Mini's firmware, Pi installer, hub and driver were removed from this repository on 2026-12-22; paths below that no longer exist
  are in ItsMeATaco/mbox2-mini-open-firmware. They are for the Mini: do not run them on this unit. `pi/flash.sh`
  writes Mini firmware unless given `--scan`. Over USB the Mini and full-size unit look the same on
  Avid's firmware (0DBA:3000).
- Interface 0 is Avid's DFU (download only, so the installed firmware can't be read out). Don't send
  DFU requests from test programs.

## Verified on the unit (from WSL, Linux 6.18)
- 0DBA:3000, bcdDevice 1.38, bus powered 500 mA. Full dump: `lsusb-1.38.txt`, raw: `descriptors-1.38.bin`.
- Linux's `snd-usb-audio` boot quirk succeeded on 1.38 ("Digidesign Mbox 2: 24bit 48kHz").
- No audio has been played or recorded yet.

| IF | Alts | Endpoints | Content |
|----|------|-----------|---------|
| 0 | 0 | none | DFU |
| 1 | 0 | none | UAC1 audio control |
| 2 | 0,2,3 | 03 OUT async, 83 feedback | stereo playback, 24-bit |
| 3 | 0,2,3,6 | 04 OUT, 84 feedback | stereo playback, 24-bit; alt 6 = 16-bit IEC61937 AC-3 |
| 4 | 0,2,3 | 85 IN (alt 2 async, alt 3 sync) | stereo capture, 24-bit |
| 5 | 0,2,3 | 86 IN (alt 2 async, alt 3 sync) | stereo capture, 24-bit |
| 6 | 0 | 81 int IN, 82 bulk IN, 02 bulk OUT | vendor MIDI (Linux: "midiman" type, out 02, in 81) |

There is no alt setting 1. Rates are declared as the range 8000-48000. Max packet 296.

## Not verified
- Sample byte order is big-endian (Linux quirk table says S24_3BE).
- IF3 is S/PDIF out (guess, from the AC-3 alt). Which of IF4/IF5 is analog is unknown.
- Whether all four streams run at once (the chip has 1832 bytes of endpoint buffer).
- Front-panel controls and phantom power work without any host software.

## Startup sequence (from Linux `sound/usb/quirks.c`, snd_usb_mbox2_boot_quirk; re-read the source)
1. Vendor IN: bmRequestType C0, bRequest 85, wValue 0001, wIndex 0, length 18. Reply byte 0: 01 =
   loading (retry every 500 ms, up to 10 times), 02 = ready. The kernel requires config wTotalLength 646.
2. Re-read the device descriptor, reset the configuration.
3. `mbox2_setup_48_24_magic`: UAC1 sampling-frequency requests on endpoints 85, 86 and 03 (48000 =
   80 BB 00). Its request direction bytes are odd; copy the source, or send normal SET_CUR (22/01).

## Next step: test program
1. Put WinUSB on the whole device in Device Manager (see `src/firstinstall` for how this repo does the
   same for DFU). Reversible. It must cover all interfaces, not one child of the composite device.
2. C++ probe: startup sequence, select alts, set 48 kHz, isochronous WinUSB transfers: tone to IF2
   (byte-swapped, paced by the feedback endpoint), record IF4 and IF5 to WAV.
3. Owner maps inputs and outputs by ear. Keep monitor levels low for the first tone.
Then: ASIO driver (reuse the shell in `src/asio`, replace the WASAPI engine, 4 in / 4 out), MIDI in the
same process (WinUSB handle is exclusive) bridged to a virtual MIDI port.

## Firmware 1.43
Not needed for the above. Official fix: some DAT decks locked to 44.1 kHz instead of 48 kHz when
recording from the Mbox 2's S/PDIF input. Linux users also report noisy inputs or startup failures on older
versions. Flashing is download-only DFU; a failure would need a wired EEPROM write to recover.
Sources: https://duc.avid.com/home/forum/legacy-products/-003-mbox-2-digi-002-original-mbox-digi-001-win/176417-mbox-2-firmware-v1-43-dat-issue-fix?t=184549
and https://www.zamaudio.com/?p=97

## WSL attach (only for inspection; audio over USB/IP is unreliable)
usbipd-win 5.3.0: `usbipd attach --wsl --busid 3-13`; give back with `usbipd detach --busid 3-13` and
`usbipd unbind --busid 3-13`.
