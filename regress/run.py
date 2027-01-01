#!/usr/bin/env python3
"""Regression tests. Takes about two minutes; prints ok, FAIL or skipped for each test, and ends with an error if any failed.

usage: python regress/run.py [--no-device] [--midi NAME] [--loop-cable] [--linux]
  (nothing)      what needs no Mbox 2, then what needs one connected by USB, with the installed program running
  --no-device    only what needs no Mbox 2
  --midi NAME    also MIDI: another interface, with NAME in its name, has both its plugs in the Mbox 2's MIDI sockets
  --loop-cable   also a cable from "Mon Out L" to line input 1. Plays a quiet tone; the input's gain must be up
  --linux        also Linux's own USB sound driver, through WSL's "Ubuntu" as root, with usbip and g++ in it

Build first (docs/mbox2-full/BUILD.md). Close music programs: the tests change the Mbox 2's sample rate. They are silent, except
for --loop-cable. For hours of use there is stress.py."""
import argparse, math, os, re, subprocess, sys, tempfile, time, wave

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
BUILD = os.path.join(ROOT, 'build-full', 'Release'); X86 = os.path.join(ROOT, 'build-x86', 'Release')
INSTALLED = os.path.join(os.environ.get('ProgramFiles', r'C:\Program Files'), 'Mbox2Usb', 'mbox2usbw.exe')
counts = {'ok': 0, 'FAIL': 0, 'skipped': 0}

def report(result, name, note=''):
    counts[result] += 1; print(f'{result:8}{name}' + (f'   {note}' if note else ''), flush=True)
def start(*command): return subprocess.Popen([str(c) for c in command], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
def finish(process, timeout=120):
    try: return process.communicate(timeout=timeout)[0], process.returncode
    except subprocess.TimeoutExpired: process.kill(); return process.communicate()[0] + '\ntook too long', 1
def exe(name, folder=BUILD): return os.path.join(folder, name + '.exe')
def py(name, *args): return start(sys.executable, os.path.join(HERE, name), *args)
def last(text): return (text.strip().splitlines() or ['no output'])[-1][:150]
def lines(name, result):  # a test that prints ok and FAIL itself
    text, code = result; bad = [l for l in text.splitlines() if l.startswith('FAIL')]; good = sum(l.startswith('ok') for l in text.splitlines())
    report('FAIL' if code or bad or not good else 'ok', name, ' | '.join(bad)[:300] or (f'{good} checks' if not code and good else last(text)))

def asio(seconds, rate, buffer, folder=BUILD, *more):
    return start(exe('asiotest', folder), '--registered', 'run', seconds, '--rate', rate, '--buffer', buffer, '--signal', 'silence', *more)
def asio_ok(result):  # (whether nothing was lost, what to print)
    text, code = result; ran = re.search(r'ran .*?: (\d+) callbacks \(([\d.]+) expected\)', text)
    d = re.search(r'driver: \d+ periods, (\d+) input underruns, (\d+) input waits, (\d+) dropped, (\d+) realigned, (\d+) capture gaps, (\d+) late', text)
    if not ran or not d: return False, last(text)
    under, own, dropped, realigned, gaps, late = map(int, d.groups())  # `late` has `own` in it
    found = [f'{n} {what}' for n, what in ((own, 'times this program was late'), (late - own, 'times the Mbox 2 ran out of sound'), (gaps, 'ms of input lost'), (dropped, 'buffers skipped'), (under + realigned, 'others')) if n]
    if abs(int(ran[1]) - float(ran[2])) >= 5 + .02 * float(ran[2]): found.append(f'{ran[2]} buffers expected')
    if code: found.append(f'exit code {code}')
    return not found, f'{ran[1]} buffers' + (': ' + ', '.join(found) if found else '')
def play(seconds, rate): return start(exe('winplay'), 'silence', seconds, rate)
def play_ok(result):
    text, code = result; m = re.search(r'(\d+) over 1.5 periods; Windows sees the device run at ([\d.]+) Hz(.*)', text)
    return bool(m) and not code and not int(m[1]), (f'{m[1]} times Windows asked late, ' * (m[1] != '0') + f'{m[2]} Hz{m[3]}') if m else last(text)
def record(seconds, *more): return start(exe('winrec'), 'level', seconds, *more)
def record_ok(result):
    text, code = result; line = next((l for l in text.splitlines() if l.startswith(('ok', 'FAIL'))), last(text)); return not code and line.startswith('ok'), line[6:]
def all_ok(name, *results): report('ok' if all(r[0] for r in results) else 'FAIL', name, '; '.join(r[1] for r in results))
def connected(): return os.path.exists(INSTALLED) and subprocess.run([INSTALLED, '--virtual-present']).returncode == 0

def without_device():
    print('Without a Mbox 2'); conversion = start(exe('resampletest')); stall = py('stalltest.py', exe('mbox2usb')); skip = py('skiptest.py', exe('mbox2usb'))
    lines('sample rate conversion', finish(conversion)); lines('Windows stops reading: the sound goes on, and it connects again', finish(stall)); lines('Windows skips a turn: the sound goes on', finish(skip))
    lines('ASIO: sharing, mixing, several programs', finish(start(exe('sharetest'))))  # alone: it measures time
    if os.path.exists(exe('sharetest', X86)): lines('the same for 32-bit programs', finish(start(exe('sharetest', X86), 'together')))
    else: report('skipped', 'the same for 32-bit programs', 'build-x86 has no sharetest')

def with_device():
    print('With the Mbox 2 on USB')
    for rate in 44100, 48000: all_ok(f'Windows plays at {rate} Hz', play_ok(finish(play(3, rate))))
    all_ok('Windows records inputs 1 and 2', record_ok(finish(record(3)))); all_ok('Windows records from S/PDIF', record_ok(finish(record(3, 'spdif')))); time.sleep(3)
    for rate in 44100, 48000:
        for buffer in 64, 256: all_ok(f'ASIO at {rate} Hz, buffer {buffer}', asio_ok(finish(asio(2, rate, buffer))))
    p, r = play(8, 44100), record(8); time.sleep(1.5); first = asio(5, 48000, 128); time.sleep(.5); second = asio(3, 48000, 256, X86 if os.path.exists(exe('asiotest', X86)) else BUILD)
    time.sleep(1); refused = finish(asio(1, 44100, 128))[0]
    all_ok('two ASIO programs while Windows plays and records', asio_ok(finish(first)), asio_ok(finish(second)), play_ok(finish(p)), record_ok(finish(r)))
    report('FAIL' if 'ran ' in refused else 'ok', 'an ASIO program at another rate is refused meanwhile')
    results = [asio_ok(finish(asio(.5, rate, 128))) for rate in [44100, 48000] * 5]
    report('ok' if all(r[0] for r in results) else 'FAIL', 'ten changes of rate', '; '.join(r[1] for r in results if not r[0]))

def midi(name):
    print('With a MIDI cable')
    for a, b in ('Mbox 2', name), (name, 'Mbox 2'): lines(f'notes and a long message, {a} to {b}', finish(py('mmtest.py', a, b, 300, 5, '--sysex')))
    for a, b in ('Mbox 2', name), (name, 'Mbox 2'):
        text, _ = finish(py('midigap.py', a, b)); m = re.match(r'(\d+) of (\d+)', last(text))
        report('ok' if m and m[1] == m[2] and int(m[2]) > 100 else 'FAIL', f'notes while the rate changes, {a} to {b}', m[0] if m else last(text))

def loop_cable():
    print('With a loop cable'); peaks = []
    for signal in ('silence', 'tone'):
        path = os.path.join(tempfile.gettempdir(), 'mbox2loop.wav')
        text, _ = finish(start(exe('asiotest'), '--registered', 'run', 2, '--rate', 48000, '--buffer', 256, '--signal', signal, '--level', -30, '--record', path))
        try:
            with wave.open(path) as w: channels, width, n = w.getnchannels(), w.getsampwidth(), w.getnframes(); data = w.readframes(n)
            os.remove(path)
        except OSError: report('FAIL', 'the tone comes back', last(text)); return
        x = [int.from_bytes(data[i:i + width], 'little', signed=True) for i in range(24000 * channels * width, len(data), channels * width)]; peak = 0
        for i in range(0, len(x) - 479, 480):  # in pieces of 10 ms without their mean: for some seconds after a change of rate the Mbox 2's inputs drift, below 20 Hz
            part = x[i:i + 480]; mean = sum(part) / 480; peak = max(peak, max(abs(v - mean) for v in part))
        peaks.append(20 * math.log10(max(peak, 1) / 2 ** (8 * width - 1)))
    report('ok' if peaks[1] > peaks[0] + 15 else 'FAIL', 'the tone comes back', f'input 1 {peaks[0]:.0f} dB in silence, {peaks[1]:.0f} dB with it')

def linux():
    print("With Linux's sound driver"); path = '/mnt/' + ROOT[0].lower() + ROOT[2:].replace('\\', '/')
    script = f'''cd "{path}/src/mbox2usb" && g++ -std=c++20 -O2 -I. -o /tmp/mbox2usb main.cpp server.cpp -pthread && cd "{path}/regress" || exit 9
for t in "linuxtest.py 48000" "linuxrec.py 48000" "linuxrec.py 44100" "linuxplay.py 48000" "linuxplay.py 44100"; do set -- $t; echo "== $1 at $2 Hz"; RATE=$2 python3 $1 /tmp/mbox2usb; echo "exit $?"; done'''
    p = subprocess.run(['wsl', '-d', 'Ubuntu', '-u', 'root', '--', 'bash', '-s'], input=script.encode(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    parts = p.stdout.decode(errors='replace').split('== ')[1:]
    if not parts: report('FAIL', 'Linux', last(p.stdout.decode(errors='replace')))
    for part in parts: lines(part.splitlines()[0], (part, 0 if 'exit 0' in part else 1))

def main():
    a = argparse.ArgumentParser(usage=__doc__.split('usage: ')[1].split('\n')[0]); a.add_argument('--no-device', action='store_true'); a.add_argument('--midi', metavar='NAME'); a.add_argument('--loop-cable', action='store_true'); a.add_argument('--linux', action='store_true')
    o = a.parse_args(); began = time.time()
    if not os.path.exists(exe('asiotest')): sys.exit('Build it first: docs/mbox2-full/BUILD.md.')
    without_device()
    if o.linux: linux()
    else: report('skipped', "Linux's sound driver", 'needs --linux')
    if o.no_device: report('skipped', 'everything with a Mbox 2', '--no-device')
    elif not connected(): report('FAIL', 'the Mbox 2', "isn't connected, or the program isn't installed or running. Without one: --no-device")
    else:
        with_device()
        if o.midi: midi(o.midi)
        else: report('skipped', 'MIDI', 'needs a cable and --midi NAME')
        if o.loop_cable: loop_cable()
        else: report('skipped', 'sound from the output back to the input', 'needs a cable and --loop-cable')
    print(f"\n{counts['ok']} ok, {counts['FAIL']} failed, {counts['skipped']} skipped, {time.time() - began:.0f} s"); sys.exit(counts['FAIL'] > 0)
if __name__ == '__main__': main()
