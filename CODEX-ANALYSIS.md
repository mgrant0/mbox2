# Independent review of Mbox 2 on Windows

*Codex · 23 December 2026 · Reviewed through `acb78c8`*

I've reviewed the architecture, USB communication, audio engine, ASIO implementation, MIDI handling, sample-rate conversion, automatic reconnection, installer and build workflow.

My overall impression is that this is a clever and surprisingly mature solution to a difficult problem. The architecture makes sense, the code is generally well organised, and considerable thought has gone into making it behave like a normal Windows audio device.

**I would keep this architecture.** Its biggest strength is that one process owns the Mbox while ordinary Windows applications and low-latency music software can use it together. The project also makes unusually good use of simulated hardware and numerical tests to check individual parts of the design.

I would keep the experimental label until there is more evidence from other PCs and long recording sessions. The [tested configurations](docs/mbox2-full/TESTED.md) are a good starting point for anyone considering installation. The [open questions](#current-concerns-and-further-testing) follow the general review.

## How it works

Windows sees a standard USB audio and MIDI device. The bridge handles the special startup and streaming requirements of the full-size Mbox 2. The Mbox retains its original firmware throughout.

```text
       Windows applications             Music applications
       Browser, Spotify, etc.           Ableton, Reaper, etc.
                 │                              │
                 ▼                              ▼
       Windows audio and MIDI             ASIO driver DLL
              drivers                           │
                 │                         Shared memory
                 ▼                              │
         Virtual USB device                     │
           (usbip-win2)                         │
                 │                              │
           Local USB/IP                         │
                 │                              │
       ┌─────────▼──────────────────────────────▼────────┐
       │                 mbox2usbw.exe                  │
       │                                                │
       │   Virtual USB server       ASIO client manager │
       │             │                       │          │
       │             └───────────┬───────────┘          │
       │                         │                      │
       │             Mixing and resampling              │
       │                         │                      │
       │              Physical audio engine             │
       └─────────────────────────┬──────────────────────┘
                                 │
                         VBoxUSB driver
                                 │
                                 ▼
                         Physical Mbox 2
```

The arrows show the playback path. Recorded audio travels back up through the same components.

### Taking control of the physical Mbox

The installer uses usbipd-win to associate the Mbox with the signed VirtualBox USB driver.

This gives the bridge direct access to the USB device, including the ability to issue control requests and submit audio transfers.

The [USB code](src/mbox2probe/usb.cpp), [startup routine](src/mbox2probe/startup.h) and [audio engine](src/mbox2full/asio/engine.cpp) bring the hardware online in seven steps.

1. Identify the device by its vendor and product IDs.
2. Check the configuration descriptor against the expected hardware.
3. Select the USB configuration.
4. Issue the special startup request required by the Avid firmware.
5. Wait for the hardware to report that it is ready.
6. Request the selected sample rate.
7. Enable the appropriate streaming interfaces.

This is based on the existing Linux Mbox 2 startup behaviour.

I particularly like the explicit hardware identification checks. They reduce the chance of accidentally sending device-specific commands to an unsupported model.

### Creating a virtual sound card

The software implements its own virtual USB device in [device.h](src/mbox2usb/device.h) and [server.cpp](src/mbox2usb/server.cpp).

The USB descriptors advertise the following capabilities.

- Stereo playback
- Stereo analogue recording
- Stereo S/PDIF recording
- MIDI input and output
- 24-bit audio
- 44.1 and 48 kHz sample rates

A local USB/IP server presents this device to usbip-win2, which creates a virtual USB connection inside Windows.

Windows then loads its existing USB audio and MIDI drivers.

This is probably the most ingenious part of the project. It avoids the considerable engineering and distribution overhead of maintaining a custom Windows kernel audio driver.

### Keeping the audio synchronised

The physical Mbox provides the underlying audio timing.

The engine receives USB audio packets, maintains queues of pending transfers and delivers audio to the bridge in blocks of 64 sample frames.

| Sample rate | Duration of 64 frames |
|---|---:|
| 44.1 kHz | 1.45 ms |
| 48 kHz | 1.33 ms |

The engine measures the actual incoming rate and manages playback queues to accommodate timing differences.

The bridge then distributes the captured audio, collects playback audio and mixes in the ASIO clients.

These block durations are only part of the round-trip latency. The hardware queues and the music application's buffer size also contribute.

I particularly like the way the [USB/IP writer](src/mbox2usb/server.cpp#L232) handles a slow virtual port. It takes a batch of replies, releases the shared lock and then sends the data. The physical audio thread can keep serving ASIO while the writer waits for Windows. A queue limit and a send timeout let the bridge drop a stalled connection.

### How ASIO works

ASIO applications load a conventional ASIO DLL. The DLL communicates with the running bridge through shared memory and Windows events.

This bypasses the virtual USB audio path for ASIO applications.

The two processes exchange the following data through shared memory.

- Captured analogue audio
- Captured digital audio
- Individual playback buffers for each ASIO client
- Sample positions
- Timing and dropout statistics
- Sample-rate and clock requests
- Client activity information

The implementation supports up to eight simultaneous ASIO clients.

The bridge combines their playback with ordinary Windows playback.

This is a particularly good architectural decision because a single process owns the physical hardware. Individual ASIO applications do not have to negotiate access to the USB device themselves.

The [mixer](src/mbox2usb/share.cpp#L98) adds all sources in 32-bit accumulators and limits the result once, when converting back to 24 bits. That preserves the correct level when loud signals from different programs partially cancel each other out.

### Handling different sample rates

The hardware can operate at only one sample rate at a time.

The bridge chooses the rate according to the active streams.

| Situation | Behaviour |
|---|---|
| ASIO application active | ASIO determines the hardware rate |
| Multiple ASIO applications | They must agree on the rate |
| S/PDIF recording active without ASIO | Attempts to follow the external clock |
| Windows applications only | Selects a rate appropriate to the active streams |
| Windows stream at a different rate | Software resampling |

There is also a two-second grace period to avoid repeatedly changing the hardware rate when music applications briefly close and reopen their drivers.

For example, a music application can work at 44.1 kHz while Windows plays a 48 kHz stream. The bridge converts the Windows audio to 44.1 kHz. If the hardware clock itself changes, the bridge can briefly supply silence to Windows to keep its streams open.

### Automatic connection and recovery

The [connection manager](src/mbox2usb/auto.cpp) starts at sign-in, watches for USB device changes, opens the physical Mbox, starts the virtual device and monitors both connections.

It also handles sleep, resume, unplugging and reconnecting.

The installer additionally creates a boot-time repair task to handle cases where the underlying USB driver fails to start.

The [MIDI recovery code](src/mbox2full/asio/engine.cpp#L452) handles input and output independently. It retries a failed endpoint with progressively longer waits, up to one second. That gives the connection a chance to recover during a long session, although individual notes can still be lost during a USB failure.

## What I particularly like

### The separation of responsibilities

| Component | Responsibility |
|---|---|
| [mbox2probe](src/mbox2probe) | Physical USB communication and hardware startup |
| [mbox2full/asio/engine.cpp](src/mbox2full/asio/engine.cpp) | Physical audio streaming and timing |
| [mbox2usb/device.h](src/mbox2usb/device.h) | Virtual USB descriptors |
| [mbox2usb/server.cpp](src/mbox2usb/server.cpp) | USB/IP protocol and virtual transfers |
| [mbox2usb/bridge.cpp](src/mbox2usb/bridge.cpp) | Routing, conversion and clock selection |
| [mbox2usb/share.cpp](src/mbox2usb/share.cpp) | ASIO client mixing and communication |
| [mbox2full/asio/link.cpp](src/mbox2full/asio/link.cpp) | ASIO application's connection to the bridge |
| [mbox2usb/auto.cpp](src/mbox2usb/auto.cpp) | Device lifecycle and recovery |

This separation pays off in the tests. The virtual USB server can run against a simulated clock, so a developer can test a stalled Windows connection without a physical Mbox. The same audio engine serves both Windows and ASIO, so fixes to hardware timing benefit both paths.

### The resampler

The decision to include a numerical regression test for the sample-rate converter is excellent.

The [test](src/mbox2usb/resampletest.cpp) feeds the converter uneven blocks, then compares the result with a sine wave at the destination rate. That checks both the quality of the conversion and how the filter carries its state across block boundaries.

I ran the portable test on Linux at `c20f2f8`. **All nine cases passed.** The residual is the energy outside the expected tone, expressed relative to the input level. More negative values indicate less unwanted signal.

| Conversion | Frequency | Measured residual |
|---|---:|---:|
| 48 → 44.1 kHz | 100 Hz | −125.5 dB |
| 44.1 → 48 kHz | 100 Hz | −130.6 dB |
| 48 → 44.1 kHz | 997 Hz | −120.2 dB |
| 44.1 → 48 kHz | 997 Hz | −129.8 dB |
| 48 → 44.1 kHz | 10 kHz | −116.5 dB |
| 44.1 → 48 kHz | 10 kHz | −130.7 dB |
| 48 → 44.1 kHz | 19.9 kHz | −117.0 dB |
| 44.1 → 48 kHz | 19.9 kHz | −104.4 dB |

The 23.99 kHz rejection test also passed, with the unwanted tone attenuated by approximately 113.5 dB.

The rejection case is particularly useful. A 23.99 kHz tone is above the highest frequency a 44.1 kHz stream can represent. Suppressing it prevents it from reappearing at a lower frequency. These measurements describe the software converter alone.

### How the project tests reliability

I like that the tests ask what happens after a failure. For example, the [stalled-port test](regress/stalltest.py) checks that the simulated audio clock keeps advancing, the stalled connection closes and a new client can connect. That last check matters to someone trying to get back to work after a fault.

The [regression suite](regress/README.md) also covers MIDI loopback, audio patterns, multiple ASIO clients, Windows playback and recording, and rate changes. The [stress test](regress/stress.py) combines Windows streaming and ASIO rate changes with deliberate application crashes while tracking memory, handles and threads.

### What has been verified

My earlier Linux checks also confirmed that the portable USB/IP server could list the simulated device and shut down cleanly. My assessment of the Windows implementation is based on source review. I did not run the Windows drivers or test the physical hardware.

- The [project test record](docs/mbox2-full/TESTED.md) reports a successful
  regression run with MIDI at `4cc76fe` on Intel x64, Windows 11 Pro 24H2,
  firmware 1.38, usbipd-win 5.3.0 and usbip-win2 0.9.8.1. Ableton Live 12
  was tried on an earlier build.
- The maintainer reports recovery after 155 deliberately induced MIDI
  errors and successful recovery from a stalled virtual port. These results
  were not independently reproduced here.

---

## Current concerns and further testing

### Investigating the reported dropout

The cause of the dropout reported during stress testing remains open. These are the most useful distinctions to make before
changing buffer sizes or thread priorities.

#### One ASIO underrun can appear as two troubles

[Link::stats](src/mbox2full/asio/link.cpp#L229) includes the client's
`dry` delta in both `input_waits` and `late_periods`. The latter also
includes device lateness. [asio_ok](regress/run.py#L35) adds both fields.
One dry transition with no other errors therefore prints **2 troubles**.
This inflates the total but cannot turn a clean run into a failure.
Several clients can also report the same physical event.

Preserve the raw driver line per failure, with time, process ID, rate and
buffer size. Report client starvation as `input_waits` and device lateness
as `late_periods - input_waits` within a valid session. Keep skipped
buffers and capture gaps separate. They can describe the same incident.

#### A new session can inherit old counter values briefly

[Engine::Stream](src/mbox2full/asio/engine.cpp#L130) resets the engine
counters on restart. [Share::Start](src/mbox2usb/share.cpp#L33) publishes
the new session as alive while the shared device counters still hold their
previous values. [Share::Turn](src/mbox2usb/share.cpp#L124) refreshes them
on the first audio block. A client starting in between can
[save an old baseline](src/mbox2full/asio/link.cpp#L160) and later subtract
it from a smaller unsigned value.

Look for very large counts near 2⁶⁴ immediately after a switch following a
session with errors. Ordinary small counts make this explanation unlikely.
Publish the new device counters before setting `alive`. A regression can
seed nonzero counters, restart and sample the baseline before the first turn.

#### A failed timing check needs its own explanation

[asiotest](src/asio/asiotest.cpp#L365) measures elapsed time after
[Driver::stop](src/mbox2full/asio/driver.cpp#L142), which includes logging.
Slow shutdown can increase expected callbacks after callbacks have stopped.
If a failure reports **0 troubles**, compare actual and expected callback
counts and measure elapsed time immediately before stopping. Also check the
process exit code, which `asio_ok` currently discards.

The [Windows playback check](src/mbox2usb/winplay.cpp#L135) measures long
wake intervals. The [stress workload](regress/stress.py) plays silence and
deliberately changes clocks. Neither callback timing nor silence can establish
sample continuity. Use a known signal and physical loopback in a separate
run to verify audible loss. Separate steady streaming from rate changes.

#### Where to look for real missed deadlines

- **Client only.** [Link::Turn](src/mbox2full/asio/link.cpp#L269) skips
  buffers when too far behind. Compare client dry transitions, skipped
  buffers and callback duration by buffer size. A delayed wake can occur
  even when the host callback itself is fast.
- **Several clients together.** The engine increments the same lateness
  counter for [failed output completions](src/mbox2full/asio/engine.cpp#L225)
  and [long intervals between submissions](src/mbox2full/asio/engine.cpp#L378).
  Track these separately. With default settings the interval threshold is
  4 ms at either rate. Crossing it flags a possible underrun. Confirming a break
  in the waveform requires an audio measurement.
- **Around MIDI errors.** Endpoint abort, clear and error logging still run
  on the physical engine thread. Measure their duration if failures coincide
  with retries. The writer thread removes socket waits, but the audio path
  still shares the server mutex and allocates some reply buffers.

For diagnosis, collect timestamps and counters in a bounded memory buffer
and write them out later. Logging every block to disk could disturb the
timing being measured.

### Other priorities

1. **Check internal rate changes.** [SetRate](src/mbox2probe/startup.h#L25)
   logs refusals and continues. Compare the requested rate with the engine's
   measured rate once it settles. Handle external clock loss separately.
2. **Preserve existing installations.** [Setup](src/mbox2usb/setup.iss)
   can change the USB binding before installation completes. Uninstall
   unbinds even if the user already had a binding. Record which changes
   setup made and test rollback, upgrades and multiple signed-in users.
3. **Expand compatibility evidence.** Retain the signed helper drivers and
   record working combinations in the [tested versions table](docs/mbox2-full/TESTED.md).
   Prioritise another PC, a real S/PDIF source including signal loss,
   Windows on ARM, and simultaneous real music applications.

### Suggested tests before a wider release

I would use these as starting points for repeatability testing. The four-hour stress run was still in progress at the time of this review.

| Test | Suggested duration or repetitions |
|---|---:|
| Continuous duplex recording and playback | 24–48 hours |
| Repeated 44.1/48 kHz switching | 1,000 changes |
| Physical unplug and reconnect | 100 cycles |
| Sleep and resume | 50 cycles |
| Hibernate and resume | 20 cycles |
| MIDI input and output under audio load | 8 hours |
| Two real DAWs simultaneously | Several hours |
| ASIO application crash and restart | 100 cycles |
| Installation, upgrade and removal | Several clean Windows installations |
| S/PDIF signal loss and restoration | Repeated cycles |
| CPU and disk load during recording | Several hours |

I would monitor memory usage, handle count, queue depth, worst-case callback duration, dropped samples and MIDI errors throughout these tests.

I would also test different USB controllers, hubs, laptops on battery power, and machines with different processor architectures.
