# Independent review of Mbox 2 on Windows

*Codex · 25 December 2026 · Reviewed through `30a14cb`*

I've reviewed the architecture, USB communication, audio engine, ASIO implementation, MIDI handling, sample-rate conversion, automatic reconnection, installer and build workflow.

My overall impression is that this is a clever and surprisingly mature solution to a difficult problem. The architecture makes sense, the code is generally well organised, and considerable thought has gone into making it behave like a normal Windows audio device.

**I would keep this architecture.** Its biggest strength is that one process owns the Mbox while ordinary Windows applications and low-latency music software can use it together. The project also makes unusually good use of simulated hardware and numerical tests to check individual parts of the design.

The strongest new evidence comes from [nine hours of stress testing, comparisons on three PCs and deliberate timing faults](#stress-testing-and-what-it-shows). The project also demonstrated sample-for-sample agreement between Windows and ASIO recordings from a real digital source.

**I would use this driver today for everyday audio, MIDI and home recording.** The [comparison with a Focusrite Scarlett Solo](#comparison-with-a-scarlett-solo) puts the occasional dropouts under heavy load in perspective. The [tested configurations](docs/mbox2-full/TESTED.md) are a good starting point for anyone considering installation. The [open questions](#current-concerns-and-further-testing) follow the general review.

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
       ┌─────────▼──────────────────────────────▼───────┐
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

The [engine](src/mbox2full/asio/engine.cpp#L370) measures the incoming rate and matches each outgoing USB packet to the corresponding input packet size. This matters at 44.1 kHz, where a millisecond contains 44.1 frames on average and the hardware must vary the number of whole frames it sends.

There are three different units here. The Mbox sends a packet every millisecond. The driver now groups two packets into each USB transfer by default. The bridge still works in 64-frame blocks. A music program chooses its own buffer size independently.

With the default six-millisecond safety margin, the [output queue calculation](src/mbox2full/asio/engine.cpp#L61) reserves ten milliseconds at either rate. That gives Windows more time to deliver USB completions, at the cost of additional monitoring latency.

The bridge then distributes the captured audio, collects playback audio and mixes in the ASIO clients.

These block durations are only part of the round-trip latency. The hardware queues and the music application's buffer size also contribute.

I particularly like the way the [USB/IP writer](src/mbox2usb/server.cpp#L233) handles a slow virtual port. It takes a batch of replies, releases the shared lock and then sends the data. The physical audio thread can keep serving ASIO while the writer waits for Windows. A queue limit and a send timeout let the bridge drop a stalled connection.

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

The [mixer](src/mbox2usb/share.cpp#L124) adds all sources in 32-bit accumulators and limits the result once, when converting back to 24 bits. That preserves the correct level when loud signals from different programs partially cancel each other out.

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

Windows associates the USB driver with a particular socket. When the Mbox moves to another socket, the [connection manager](src/mbox2usb/auto.cpp#L234) asks a scheduled task to set up the driver there. A separate task handles repair at boot. The ordinary sign-in process can keep running without administrator privileges.

I like the way the program handles an unplugged Mbox. Once the initial checks finish it normally waits for Windows device notifications. If notification registration fails it falls back to periodic checks.

The [MIDI recovery code](src/mbox2full/asio/engine.cpp#L487) handles input and output independently. It retries a failed endpoint with progressively longer waits, up to one second. That gives the connection a chance to recover during a long session, although individual notes can still be lost during a USB failure.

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

### What I verified and what the project measured

In addition to the numerical tests above, I compiled the portable USB/IP server on Linux at `c20f2f8`, listed the simulated device and verified clean shutdown. For this update I reviewed the source, regression code and project records. The Windows and hardware measurements below come from the project's [test results](docs/mbox2-full/TESTED.md) and [engineering notes](docs/mbox2-full/HANDOFF.md#L234-L252). I did not repeat those experiments.

## Stress testing and what it shows

### Nine hours of mixed use

The desktop ran playback, recording and MIDI for nine hours, with one minute of heavy load every 20 minutes. The [stress program](regress/stress.py) starts and stops ASIO clients at both rates, deliberately terminates some clients and switches S/PDIF recording on and off while Windows streams remain active.

**All MIDI arrived, the bridge stayed up and its memory use showed no sustained growth.** Outside the heavy-load intervals the project still recorded roughly two short losses per hour, each lasting 1–2 ms. This is good evidence for long-running stability. A recording can still contain gaps even when the application stays healthy.

The [engineering notes](docs/mbox2-full/HANDOFF.md#L251-L252) date this run **before** the new ASIO waiting logic. The loss rate on the current code over an equally long run remains an open question.

### Why two milliseconds per transfer helped

The project traced pauses of 5–15 ms in Windows USB processing. The traces implicated work in VBoxUSB and network activity on the same processor. Experiments suggested that only a few transfers reached the controller at a time. Grouping two milliseconds into each transfer lets the controller cover more time during a pause. Four-millisecond transfers also reduced USB loss, but delivered too many blocks at once for some small ASIO buffers.

The [before-and-after measurements](docs/mbox2-full/HANDOFF.md#L234-L244) are particularly useful because they include the machine where losses persisted. The figures combine missing input packets and failed output transfers. Each pair shows **input + output**.

| PC | Earlier 1 ms transfers | Revised 2 ms transfers |
|---|---:|---:|
| Core i7-5820K desktop | 147 + 159 | 0 + 0 |
| ThinkPad X1 Carbon Gen 6 | 8 + 6 | 0 + 0 |
| Yoga 9 15IMH5 | 40 + 17 | 5 + 1 |

The [revised heavy-load test](docs/mbox2-full/TESTED.md#under-heavy-load) ran for 4½ minutes on each PC at 48 kHz with a 128-frame ASIO buffer, alongside Windows playback and recording. The safety margin also increased from 3 to 6 ms. The comparison supports the combined change. It cannot isolate the contribution of each setting, and an output failure now covers twice as much audio.

### Giving ASIO time to catch up

Even when the USB queue survives a pause, several blocks can arrive together. If the bridge immediately consumes all of them, a music program can miss its turn before Windows has scheduled it to run.

The [engine estimates how much time remains](src/mbox2full/asio/engine.cpp#L375-L380) before the next output must be submitted. [Share::WaitForOutput](src/mbox2usb/share.cpp#L108) spends some of that time waiting for a previously responsive client. A host that misses a full block stops qualifying for the wait until it catches up. I like this compromise because it limits how much one stalled program can delay the others.

The project tested this directly on the Mbox by introducing 5–6 ms pauses twice a second under heavy load. Three clients used 64, 128 and 256 frames together, with two minutes per condition.

| Deliberate pauses | Late responses | Skipped buffers |
|---|---:|---:|
| Without waiting | 27 | 47 |
| With deadline-based waiting | 0 | 0 |

This is the most convincing test of the timing change. It reproduces a specific failure, changes one behaviour and checks the outcome. The [shared-memory test](src/mbox2usb/sharetest.cpp#L316) also lets developers exercise this case without the hardware.

### Comparison with a Scarlett Solo

The project ran the Mbox 2 alongside a Focusrite Scarlett Solo (4th Gen) using Focusrite’s own driver on the same PC at 48 kHz. In that [short side-by-side test](docs/mbox2-full/TESTED.md#next-to-a-focusrite-scarlett-solo) neither interface reported a loss during 45 seconds without added load at 128 frames. Under deliberately heavy load at the same buffer size, both experienced dropouts. Both completed the 90-second comparison at 256 frames without a reported loss. A separate Mbox run at 256 lost three packets.

The two drivers counted different events and reported different round-trip latencies at 128 frames, 14.5 ms for the Scarlett and 20.4 ms for the Mbox. Those differences and the short runs limit how closely we can compare the drivers.

What I find reassuring is that even the manufacturer-supported interface experienced dropouts under heavy load at a small buffer size. **I see no reason to postpone everyday use of the Mbox 2 on the strength of these results.** For either interface, I would choose a buffer size by trying a typical project on the PC where I plan to record. The [usage guide](docs/mbox2-full/USING.md) explains the available adjustments.

## S/PDIF input with a real source

On the ThinkPad, a Sony Blu-ray player supplied 44.1 kHz audio from two CDs over coaxial S/PDIF. At `cee4486`, Windows and ASIO captured **identical samples in all four simultaneous recordings**. Repeated takes of the same track also matched for 92 seconds on one disc and the overlapping 40 seconds on the other. See the [digital input results](docs/mbox2-full/TESTED.md#spdif-input).

The repeated takes are especially valuable. Windows and ASIO share the same physical capture path, so both could reproduce the same upstream glitch. Comparing separate plays adds a check for intermittent loss before the paths split. A comparison with the original CD samples would additionally test absolute fidelity.

## Current concerns and further testing

### Recording continuity

The earlier reporting problems have been addressed. The [test runner](regress/run.py#L35) separates client lateness from device lateness and checks exit status. [Session startup](src/mbox2usb/share.cpp#L58) clears counters before clients can read them. The [ASIO test](src/asio/asiotest.cpp#L365) measures elapsed time before shutdown, and a [late first callback](src/mbox2full/asio/link.cpp#L278) establishes the start position.

To measure how often brief losses occur with the latest timing improvements, I would repeat the overnight mixed workload and follow it with a steady recording of a known signal. The stress test exercises recovery well, but its silent playback cannot reveal every discontinuity. Compare recorded samples and correlate each gap with client, USB and timing events.

Two details matter when interpreting the counters.

- [Output completion failures](src/mbox2full/asio/engine.cpp#L232-L241) and [long intervals between output attempts](src/mbox2full/asio/engine.cpp#L411-L415) both increment `late_`. A single stall can produce both. Separate these measurements before converting event counts to milliseconds of lost sound.
- The [ASIO wait](src/mbox2usb/share.cpp#L115-L121) checks its deadline before sleeping. Windows may wake the thread after that deadline. Measure the remaining time at actual submission on machines that still lose packets, especially the Yoga, before increasing latency further.

### Clock changes and the start of a recording

In a [Windows-only trial](docs/mbox2-full/HANDOFF.md#L37-L41), switching from 48 kHz to the incoming 44.1 kHz clock took about 2.9 seconds. The initial audio was unusable. Allow time for the clock to settle before starting a take. Test a 48 kHz source and loss and restoration of the external signal next.

For internal clock changes, [SetRate](src/mbox2probe/startup.h#L25) still logs a refused request and continues. Compare the measured rate with the requested rate after settling so an unsuccessful change can be reported clearly.

### Installation and wider release

- **USB ownership.** [Setup](src/mbox2usb/setup.iss#L171) can change the driver binding before installation finishes. [Uninstall](src/mbox2usb/setup.iss#L292) unbinds by hardware ID even if the user had configured usbipd previously. Track prior ownership and test interrupted setup, moving between sockets, rollback and multiple signed-in users.
- **Virtual USB identity.** [The virtual device](src/mbox2usb/device.h#L11) still uses the private testing ID `1209:0003`. Before a general release, verify the project's assigned ID and test how Windows handles existing audio settings when the identity changes.
- **Coverage.** The three recorded configurations use Intel PCs and Mbox firmware 1.38. Windows on ARM, other USB controllers and simultaneous sessions in multiple real music applications would add the most useful independent evidence. The [testing page](docs/mbox2-full/TESTED.md#tell-us-about-yours) explains how to contribute results.

## Summary and recommendation

**Yes, I would recommend this driver to someone who already owns a full-size Mbox 2 and wants to use it on Windows 11.** If mine were sitting unused because its original drivers were obsolete, I would install this one.

| Intended use | My recommendation |
|---|---|
| Everyday Windows audio and listening to music | Yes |
| MIDI keyboards and synthesisers | Yes |
| Home recording and music production in a DAW | Yes |
| Recording through S/PDIF | Yes at 44.1 kHz once the clock settles. I would test a 48 kHz source first. |
| Professional recording sessions | Test the full session setup on that PC beforehand. |
| Irreplaceable live recordings | Use an independent backup recorder. |
| Live performance where an interruption would be unacceptable | Rehearse under show conditions and have a tested fallback, as I would with any interface. |

What gives me confidence is how the project tested its design. The developers reproduced timing failures, measured the effect of their changes and published the results even where losses persisted. The nine-hour run gives me confidence in the bridge's stability, and the matching digital recordings are strong evidence for capture quality at 44.1 kHz.

The main reason I still describe the driver as experimental is the limited range of systems tested. The published results cover three Intel PCs, and the bridge depends on two third-party USB drivers. Independent reports from a wider range of PCs would help establish how well these results carry over to other setups.

For music production, I would start with a **256-frame ASIO buffer** and try a typical project on the intended PC. If monitoring feels delayed, I would lower the buffer and repeat the test. Before an important session, I would record a rehearsal and listen back for gaps.
