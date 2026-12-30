<img width="2091" height="520" alt="digidesign-mbox-2" src="https://github.com/user-attachments/assets/67bf03da-0871-4319-bee7-fc42e4ed4838" />

# Mbox 2 on modern Windows

Makes a **full-size Digidesign Mbox 2** (the one with MIDI and S/PDIF sockets) work as a standard sound and MIDI device on
Windows 11 (and, newly, Windows 10), in any program. No Avid driver, no soldering, and the Mbox 2's firmware isn't touched.

**Status: experimental.**

## Features
| Feature | Status |
|---|---|
| Playback, main outputs | Works, 24-bit, 44.1 or 48 kHz, in Windows and in ASIO programs |
| Recording, inputs 1 and 2 | Works, the same |
| MIDI in and out | Works |
| Plug and play | Works: detects by itself when the Mbox 2 is plugged in or unplugged, in any USB port. Also reconnects after sign-in, sleep and hibernate |
| Low delay in music programs (ASIO) | Works; tried in Ableton Live 12 (64-bit) for a short time. The 32-bit driver passed the tests here, but hasn't been tried in a music program |
| Multiple simultaneous ASIO programs | Works; tried with Ableton Live 12 and Guitar Rig 7 together for a short time. They must all use the same sample rate |
| S/PDIF output | Works, in Windows and in ASIO programs. It always carries the same sound as the main outputs |
| S/PDIF input | Works, in Windows and in ASIO programs; tested with a Popcorn Hour A-210 media player at 44.1 and 48 kHz, and with a CD in a Sony Blu-ray player |

**Every known function of the Mbox 2 is supported.** Still to be tried with the real equipment:
- [ ] Windows on ARM

**[What it has been tested with](docs/mbox2-full/TESTED.md)** lists the versions known to work, and how it does on a very busy PC. Please
[tell us about yours](docs/mbox2-full/TESTED.md#tell-us-about-yours).

**[ChatGPT/Codex's independent review](CODEX-ANALYSIS.md)** of the design, code and stress tests, updated 25 December 2026.

## Install
Choose one. Each page has all the steps.
- **[Install the ready-made driver](docs/mbox2-full/INSTALL.md)**: download the installer and run it. This is right for most people.
- **[Build it from source](docs/mbox2-full/BUILD.md)**: for programmers, or if you'd rather not run a downloaded program.

Once it's installed: **[using it](docs/mbox2-full/USING.md)**, with sample rates, S/PDIF and what to do if something doesn't work.

## How it works
```mermaid
flowchart TB
    mbox["Mbox 2"]
    vbox["<b>1. USB driver</b><br/>from VirtualBox, installed by usbipd-win"]
    ours["<b>2. Mbox 2 driver</b><br/>this project"]
    port["<b>3. Virtual USB port</b><br/>usbip-win2"]
    win["Windows audio and MIDI"]
    asio["<b>4. ASIO driver</b><br/>this project"]
    apps["Any Windows program"]
    daw["Music programs with ASIO"]
    mbox <-->|USB cable| vbox
    vbox <--> ours
    ours <--> port
    port <--> win
    win <--> apps
    ours <--> asio
    asio <--> daw
    classDef own fill:#1f6feb,stroke:#1f6feb,color:#ffffff
    class ours,asio own
```

Blue is this project; the rest comes from other projects and from Windows.

1. **USB driver:** VirtualBox's signed driver, which [usbipd-win](https://github.com/dorssel/usbipd-win) installs, gives access to the Mbox 2.
2. **Mbox 2 driver:** the heart of this project. It speaks the Mbox 2's own language on one side, and on the other side it looks like a
   standard USB audio and MIDI device. It runs as an ordinary program, not inside the Windows kernel like most drivers.
   It starts when you sign in, and Windows tells it when the Mbox 2 is plugged in or unplugged.
3. **Virtual USB port:** the signed driver [usbip-win2](https://github.com/vadimgrn/usbip-win2) plugs that standard device into Windows, and
   Windows' own drivers do the rest. Every program can then use the Mbox 2 through Windows' built-in audio (WASAPI, DirectSound or MME)
   and MIDI.
4. **ASIO driver:** the direct way for music programs. If yours supports ASIO, use it: it has less delay (latency) than Windows' built-in
   audio. MIDI goes through Windows either way.

The code is in `src/mbox2usb`, on the audio engine in `src/mbox2full`; technical notes are in [HANDOFF.md](docs/mbox2-full/HANDOFF.md), and
the tests in [regress](regress/README.md).

> **Got the Mbox 2 Mini?** Use the original project,
> [ItsMeATaco/mbox2-mini-open-firmware](https://github.com/ItsMeATaco/mbox2-mini-open-firmware). This repository started from it
> and still uses some of its code. **Don't use its firmware or installers on a full-size Mbox 2.**

**Credits:** the ASIO driver shell, log and test host in `src/asio`, and the ASIO driver in `src/mbox2full/asio`, come from or are
adapted from ItsMeATaco's [mbox2-mini-open-firmware](https://github.com/ItsMeATaco/mbox2-mini-open-firmware).  This driver was written
with the help of Claude Code.  Credit where credit is due, I could not have done this all by myself!

License: [GPL-3.0](LICENSE), like the original. Not affiliated with Avid or Digidesign; Mbox is a trademark of Avid Technology.
The ASIO interface headers come from Steinberg's ASIO SDK under its GPLv3 option; ASIO is a trademark of Steinberg Media
Technologies GmbH.
