#!/usr/bin/env python3
"""Hours of use, to find what grows or fails only after a long time. Not part of run.py.

usage: python regress/stress.py HOURS [--midi NAME] [--loop-cable]     Ctrl+C ends it early, with a result
Needs what run.py needs. Windows plays (silence) and records all the time, while ASIO programs come and go at both rates, one of them
sometimes crashing, and S/PDIF is switched on and off; with --midi (see run.py) notes go both ways. With
--loop-cable (see run.py) one of the ASIO programs plays a quiet tone and checks that it comes back without a skip. The installed program's memory, handles and
threads are written to build-full/stress-DATE.csv twice a minute. It fails if they keep growing, if sound or notes get lost, or if the Mbox 2
disconnects. The PC must not go to sleep; other heavy work on it can cause dropouts of its own."""
import array, cmath, ctypes as C, datetime, os, random, statistics, subprocess, sys, tempfile, threading, time, wave
from ctypes import wintypes as W
from run import BUILD, ROOT, X86, asio, asio_ok, connected, exe, finish, last, play, play_ok, py, record, record_ok

k = C.WinDLL('kernel32', use_last_error=True); k.OpenProcess.restype = k.CreateToolhelp32Snapshot.restype = W.HANDLE
k.K32GetProcessMemoryInfo.argtypes = [W.HANDLE, C.c_void_p, W.DWORD]; k.GetProcessHandleCount.argtypes = [W.HANDLE, C.POINTER(W.DWORD)]
for f in 'Process32FirstW', 'Process32NextW': getattr(k, f).argtypes = [W.HANDLE, C.c_void_p]
k.CloseHandle.argtypes = [W.HANDLE]
class Entry(C.Structure): _fields_ = [('size', W.DWORD), ('u', W.DWORD), ('pid', W.DWORD), ('heap', C.c_size_t), ('m', W.DWORD), ('threads', W.DWORD), ('parent', W.DWORD), ('pri', W.LONG), ('flags', W.DWORD), ('exe', W.WCHAR * 260)]
class Memory(C.Structure): _fields_ = [('cb', W.DWORD), ('faults', W.DWORD)] + [(n, C.c_size_t) for n in ('peak', 'working', 'a', 'b', 'c', 'd', 'pagefile', 'peakpagefile', 'private')]
def measure():  # (pid, private KB, handles, threads) of the installed program
    snap = k.CreateToolhelp32Snapshot(2, 0); e = Entry(size=C.sizeof(Entry)); more = k.Process32FirstW(snap, C.byref(e)); found = None
    while more and not found:
        if e.exe.lower() == 'mbox2usbw.exe': found = (e.pid, e.threads)
        more = k.Process32NextW(snap, C.byref(e))
    k.CloseHandle(snap)
    if not found: return None
    h = k.OpenProcess(0x1000, False, found[0]); m = Memory(cb=C.sizeof(Memory)); n = W.DWORD()
    k.K32GetProcessMemoryInfo(h, C.byref(m), m.cb); k.GetProcessHandleCount(h, C.byref(n)); k.CloseHandle(h)
    return found[0], m.private // 1024, n.value, found[1]

done = threading.Event(); lock = threading.Lock(); counts = {}; troubles = []
def note(name, ok, text=''):
    with lock:
        c = counts.setdefault(name, [0, 0]); c[0] += 1; c[1] += not ok
        if not ok: troubles.append(name); print(f'{datetime.datetime.now():%H:%M:%S} FAIL  {name}: {text}', flush=True)
def windows(kind):  # in pieces of ten minutes, so there is news of the sound now and then
    while not done.is_set():
        p = play(600, 48000) if kind == 'Windows plays' else record(600)
        while p.poll() is None and not done.wait(1): pass
        if done.is_set(): p.kill(); p.communicate(); return
        note(kind, *(play_ok if kind == 'Windows plays' else record_ok)(finish(p)))
def tone_ok(path, rate):  # 300 Hz: three whole waves in every 10 ms. A skip turns the phase, silence lowers the level
    with wave.open(path) as w: x = array.array('h', w.readframes(w.getnframes()))[::w.getnchannels()]
    n = rate // 100; turn = [cmath.exp(-6j * cmath.pi * i / n) * 2 / n for i in range(n)]
    v = [sum(map(lambda a, b: a * b, x[i:i + n], turn)) for i in range(rate // 2, len(x) - n - rate // 10, n)]  # not the start and the end
    if len(v) < 50: return False, 'too short a recording'
    level = statistics.median(map(abs, v)); usual = v[len(v) // 2]
    if level < 30: return False, f'the tone is too quiet or missing ({level:.0f} of 32768)'
    bad = [i for i in range(len(v)) if abs(abs(v[i]) / level - 1) > .04]; turned = [i for i in range(1, len(v)) if abs(cmath.phase(v[i] / (v[i - 1] or 1))) > .1]
    places = sorted(set(bad + turned)); skips = sum(1 for a, b in zip([-9] + places, places) if b - a > 2)
    return not skips, f'{skips} skips, the first after {.5 + places[0] / 100:.2f} s' if skips else f'{len(v) / 100:.1f} s whole'
def programs(tone):
    rng = random.Random(1); wide = [BUILD] + [X86] * os.path.exists(exe('asiotest', X86))
    while not done.is_set():
        what = rng.random(); rate = rng.choice((44100, 48000))
        if what < .1: note('S/PDIF on and off', *record_ok(finish(record(3, 'spdif')))); done.wait(3)
        elif what < .2: p = asio(30, rate, 128); done.wait(3); p.kill(); p.communicate(); note('an ASIO program crashes', True)
        else:
            ps = [asio(rng.choice((2, 5, 15)), rate, rng.choice((64, 128, 256, 1024)), rng.choice(wide)) for _ in range(rng.choice((1, 1, 2, 3)))]
            path = os.path.join(tempfile.gettempdir(), 'mbox2stress.wav')
            if tone: q = asio(rng.choice((5, 15, 60)), rate, rng.choice((64, 128, 256, 1024)), rng.choice(wide), '--signal', 'tone', '--freq', 300, '--level', -30, '--record', path)
            for p in ps: note('ASIO programs', *asio_ok(finish(p)))
            if tone:
                ok, text = asio_ok(finish(q)); note('ASIO programs', ok, text)
                try: whole, heard = tone_ok(path, rate); os.remove(path)
                except (OSError, wave.Error) as e: whole, heard = False, str(e)
                note('the tone comes back', whole, f"{heard}; the driver's own count: {text}")
        done.wait(rng.choice((0, .5, 3)))
def notes(a, b):
    while not done.is_set():
        text, code = finish(py('mmtest.py', a, b, 2000, 20)); note(f'MIDI {a} to {b}', not code, last(text))
def main():
    try: hours = float(sys.argv[1]); name = sys.argv[sys.argv.index('--midi') + 1] if '--midi' in sys.argv else None
    except (IndexError, ValueError): sys.exit(__doc__)
    if not connected(): sys.exit("The Mbox 2 isn't connected, or the program isn't installed or running.")
    k.SetThreadExecutionState(0x80000001)  # stay awake
    path = os.path.join(ROOT, 'build-full', f'stress-{datetime.datetime.now():%Y%m%d-%H%M}.csv'); log = os.path.join(os.environ['LOCALAPPDATA'], 'Mbox2Usb', 'driver.log'); seen = os.path.getsize(log)
    threads = [threading.Thread(target=windows, args=(x,)) for x in ('Windows plays', 'Windows records')] + [threading.Thread(target=programs, args=('--loop-cable' in sys.argv,))]
    if name: threads += [threading.Thread(target=notes, args=x) for x in (('Mbox 2', name), (name, 'Mbox 2'))]
    for t in threads: t.start()
    rows = []; began = time.time(); pid = measure()[0]; print(f'until {datetime.datetime.now() + datetime.timedelta(hours=hours):%H:%M}, details in {path}', flush=True)
    try:
        with open(path, 'w') as f:
            f.write('seconds,private_kb,handles,threads\n')
            while time.time() - began < hours * 3600:
                time.sleep(min(30, max(1, hours * 3600 / 20))); m = measure()
                if not m or m[0] != pid: note('the program', False, 'it ended' if not m else 'it was started again'); pid = m[0] if m else pid
                if m: rows.append(m[1:]); f.write(f'{time.time() - began:.0f},{m[1]},{m[2]},{m[3]}\n'); f.flush()
                size = os.path.getsize(log); seen = seen if size >= seen else 0  # a new log was started
                with open(log, errors='replace') as g: g.seek(seen); new = g.read()
                seen = size
                for l in new.splitlines():
                    if 'mbox2usbw' in l and any(x in l for x in ('disconnecting', 'stream stopped', 'change failed', 'trying again', "doesn't read")): note('the log', False, l[11:170])
                if len(rows) % 60 == 0: print(f'{datetime.datetime.now():%H:%M:%S}       {m}, {len(troubles)} troubles', flush=True)
    except KeyboardInterrupt: pass
    done.set(); print('finishing...', flush=True)
    for t in threads: t.join()
    k.SetThreadExecutionState(0x80000000); bad = bool(troubles)
    for name, (n, failed) in sorted(counts.items()): print(f"{'FAIL' if failed else 'ok':6}{name}: {n} times, {failed} failed")
    # What is always there, not what comes and goes: the lowest values of the second quarter against those of the last.
    q = len(rows) // 4
    if q < 3: print('too short to tell whether anything grows'); sys.exit(bad)
    for i, (what, room) in enumerate((('private memory, KB', 512), ('handles', 8), ('threads', 1))):
        a, b = (statistics.median(sorted(r[i] for r in part)[:max(1, q // 2)]) for part in (rows[q:2 * q], rows[-q:])); grew = b - a > room; bad |= grew
        print(f"{'FAIL' if grew else 'ok':6}{what}: {a:.0f} early, {b:.0f} at the end, highest {max(r[i] for r in rows)}")
    print(f'{(time.time() - began) / 3600:.2f} hours'); sys.exit(bad)
if __name__ == '__main__': main()
