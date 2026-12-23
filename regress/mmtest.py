"""Sends notes from one Windows MIDI port to another and checks that they arrive. Through WinMM, like most programs.
usage: mmtest.py FROM TO [notes] [gap ms] [--sysex]    FROM and TO: part of the port names, e.g. "Mbox 2 MIDI" Uno"""
import ctypes as C, queue, random, sys, time
from ctypes import wintypes as W
args = [a for a in sys.argv[1:] if a[0] != '-']; FROM, TO = args[:2]
N = int(args[2]) if len(args) > 2 else 500; GAP = float(args[3]) / 1000 if len(args) > 3 else .004
mm = C.WinDLL('winmm')
class InCaps(C.Structure): _fields_ = [('m', W.WORD), ('p', W.WORD), ('v', W.UINT), ('name', W.WCHAR * 32), ('s', W.DWORD)]
class OutCaps(C.Structure): _fields_ = InCaps._fields_[:4] + [('t', W.WORD), ('vo', W.WORD), ('n', W.WORD), ('c', W.WORD), ('s', W.DWORD)]
class Hdr(C.Structure): _fields_ = [('data', C.c_void_p), ('size', W.DWORD), ('got', W.DWORD), ('user', C.c_size_t), ('flags', W.DWORD), ('next', C.c_void_p), ('res', C.c_size_t), ('off', W.DWORD), ('res2', C.c_size_t * 8)]
CB = C.WINFUNCTYPE(None, C.c_void_p, W.UINT, C.c_size_t, C.c_size_t, C.c_size_t)
mm.midiInOpen.argtypes = [C.POINTER(C.c_void_p), W.UINT, CB, C.c_size_t, W.DWORD]
mm.midiOutOpen.argtypes = [C.POINTER(C.c_void_p), W.UINT, C.c_void_p, C.c_size_t, W.DWORD]
for f in ('midiInStart', 'midiInStop', 'midiInReset', 'midiInClose', 'midiOutClose'): getattr(mm, f).argtypes = [C.c_void_p]
mm.midiOutShortMsg.argtypes = [C.c_void_p, W.DWORD]
for f in ('midiInPrepareHeader', 'midiInUnprepareHeader', 'midiInAddBuffer', 'midiOutPrepareHeader', 'midiOutUnprepareHeader', 'midiOutLongMsg'): getattr(mm, f).argtypes = [C.c_void_p, C.POINTER(Hdr), W.UINT]
def names(count, caps, S):
    out = []
    for i in range(count()):
        c = S(); caps(i, C.byref(c), C.sizeof(c)); out.append(c.name)
    return out
def pick(which, list_):
    for i, n in enumerate(list_):
        if which in n: return i
    sys.exit(f'FAIL  no port with "{which}" in its name: {list_}')
got = queue.Queue(); longs = queue.Queue()
@CB
def on_in(h, what, inst, a, b):
    if what == 0x3C3 and a & 0xFF < 0xF0: got.put((time.perf_counter(), a & 0xFFFFFF))
    if what == 0x3C4: longs.put(a)
hi, ho = C.c_void_p(), C.c_void_p()
r = (mm.midiInOpen(C.byref(hi), pick(TO, names(mm.midiInGetNumDevs, mm.midiInGetDevCapsW, InCaps)), on_in, 0, 0x30000),
     mm.midiOutOpen(C.byref(ho), pick(FROM, names(mm.midiOutGetNumDevs, mm.midiOutGetDevCapsW, OutCaps)), None, 0, 0))
if any(r): sys.exit(f'FAIL  opening: {r}')
buf = C.create_string_buffer(4096); hin = Hdr(C.cast(buf, C.c_void_p), 4096)
mm.midiInPrepareHeader(hi, C.byref(hin), C.sizeof(hin)); mm.midiInAddBuffer(hi, C.byref(hin), C.sizeof(hin))
mm.midiInStart(hi); time.sleep(.5)
rnd = random.Random(7); sent = []; errors = 0
for _ in range(N):
    m = rnd.choice([0x9F, 0x8F]) | rnd.randrange(128) << 8 | 1 << 16
    sent.append((time.perf_counter(), m)); errors += mm.midiOutShortMsg(ho, m) != 0
    if GAP: time.sleep(GAP)
end = time.time() + 3
while got.qsize() < N and time.time() < end: time.sleep(.02)
time.sleep(.1); have = [got.get() for _ in range(got.qsize())]
same = [m for _, m in have] == [m for _, m in sent]; d = []; k = 0
for t, m in have:  # by content: a lost note must not make the others look late
    j = k
    while j < len(sent) and sent[j][1] != m: j += 1
    if j < len(sent): d.append((t - sent[j][0]) * 1000); k = j + 1
d = sorted(d) or [0]
bad = not same or errors
print(('FAIL  ' if bad else 'ok    ') + f'{FROM} -> {TO}: {len(have)} of {N} notes, {errors} errors, median {d[len(d) // 2]:.2f} ms, 95% {d[int(len(d) * .95) if len(d) > 1 else 0]:.2f}, max {d[-1]:.2f}', flush=True)
if '--sysex' in sys.argv:
    msg = bytes([0xF0, 0x7D] + [i % 128 for i in range(1000)] + [0xF7]); ob = C.create_string_buffer(msg, len(msg)); ho_ = Hdr(C.cast(ob, C.c_void_p), len(msg))
    mm.midiOutPrepareHeader(ho, C.byref(ho_), C.sizeof(ho_)); mm.midiOutLongMsg(ho, C.byref(ho_), C.sizeof(ho_))
    try: longs.get(timeout=3); ok = buf.raw[:hin.got] == msg
    except queue.Empty: ok = False
    print(('ok    ' if ok else 'FAIL  ') + f'{len(msg)} byte system exclusive message, {hin.got} back'); bad = bad or not ok
    time.sleep(.1); mm.midiOutUnprepareHeader(ho, C.byref(ho_), C.sizeof(ho_))
mm.midiInStop(hi); mm.midiInReset(hi); mm.midiInUnprepareHeader(hi, C.byref(hin), C.sizeof(hin)); mm.midiInClose(hi); mm.midiOutClose(ho); sys.exit(bool(bad))
