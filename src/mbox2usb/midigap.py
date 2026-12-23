"""Shows when notes sent to FROM stop arriving at TO while ASIO changes the sample rate, and when they come back.
usage: midigap.py FROM TO [gap ms] [pause after SECONDS] [seconds]    prints notes sent/received per half second"""
import ctypes as C, os, subprocess, sys, threading, time
from ctypes import wintypes as W
FROM, TO = sys.argv[1:3]; GAP, PAUSE, LONG = [float(sys.argv[i]) if len(sys.argv) > i else d for i, d in ((3, 16), (4, 99), (5, 10))]
mm = C.WinDLL('winmm'); mm.timeBeginPeriod(1)
class InCaps(C.Structure): _fields_ = [('m', W.WORD), ('p', W.WORD), ('v', W.UINT), ('name', W.WCHAR * 32), ('s', W.DWORD)]
class OutCaps(C.Structure): _fields_ = InCaps._fields_[:4] + [('t', W.WORD), ('vo', W.WORD), ('n', W.WORD), ('c', W.WORD), ('s', W.DWORD)]
CB = C.WINFUNCTYPE(None, C.c_void_p, W.UINT, C.c_size_t, C.c_size_t, C.c_size_t)
mm.midiInOpen.argtypes = [C.POINTER(C.c_void_p), W.UINT, CB, C.c_size_t, W.DWORD]; mm.midiOutOpen.argtypes = [C.POINTER(C.c_void_p), W.UINT, C.c_void_p, C.c_size_t, W.DWORD]
for f in ('midiInStart', 'midiInReset', 'midiInClose', 'midiOutClose'): getattr(mm, f).argtypes = [C.c_void_p]
mm.midiOutShortMsg.argtypes = [C.c_void_p, W.DWORD]
def pick(which, count, caps, S):
    for i in range(count()):
        c = S(); caps(i, C.byref(c), C.sizeof(c))
        if which in c.name: return i
    sys.exit(f'no port "{which}"')
got = []
@CB
def on_in(h, what, inst, a, b):
    if what == 0x3C3 and a & 0xFF < 0xF0: got.append(time.perf_counter())
hi, ho = C.c_void_p(), C.c_void_p()
if mm.midiInOpen(C.byref(hi), pick(TO, mm.midiInGetNumDevs, mm.midiInGetDevCapsW, InCaps), on_in, 0, 0x30000) or \
   mm.midiOutOpen(C.byref(ho), pick(FROM, mm.midiOutGetNumDevs, mm.midiOutGetDevCapsW, OutCaps), None, 0, 0): sys.exit('ports busy')
mm.midiInStart(hi)
host = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'build-full', 'Release', 'asiotest.exe')
t = threading.Thread(target=lambda: (time.sleep(1), subprocess.run([host, '--registered', 'run', '1', '--clock', '0', '--rate', '44100', '--buffer', '256', '--signal', 'silence'], capture_output=True))); t.start()
start = time.perf_counter(); sent = []; k = 0
while time.perf_counter() - start < LONG:
    now = time.perf_counter() - start
    if not PAUSE <= now < PAUSE + 1: mm.midiOutShortMsg(ho, 0x9F | (k % 128) << 8 | 1 << 16); sent.append(now); k += 1
    time.sleep(GAP / 1000)
t.join(); time.sleep(.5); mm.midiInReset(hi); mm.midiInClose(hi); mm.midiOutClose(ho)
n = int(LONG * 2) + 1; s = [0] * n; r = [0] * n
for x in sent: s[min(n - 1, int(x * 2))] += 1
for x in got: r[min(n - 1, int((x - start) * 2))] += 1
print(f'{len(got)} of {len(sent)}:', ' '.join(f'{b}/{a}' for a, b in zip(s, r)))
