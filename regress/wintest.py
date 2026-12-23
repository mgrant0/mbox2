"""Checks mbox2usb.exe with the real Mbox 2, without a USB/IP driver: this script plays the computer's part of USB/IP and a
second MIDI interface (default: "Uno", its plugs in the Mbox 2's MIDI sockets) is the other end.
usage: wintest.py [name of the other interface]     Ableton etc. must not be using the Mbox 2."""
import ctypes as C, os, queue, random, socket, struct, subprocess, sys, threading, time
from ctypes import wintypes as W

OTHER = sys.argv[1] if len(sys.argv) > 1 else 'Uno'
PORT = 3241; mm = C.WinDLL('winmm'); fails = 0
def check(name, ok, note=''):
    global fails; fails += not ok; print(('ok    ' if ok else 'FAIL  ') + name, note, flush=True)

class InCaps(C.Structure): _fields_ = [('m', W.WORD), ('p', W.WORD), ('v', W.UINT), ('name', W.WCHAR * 32), ('s', W.DWORD)]
class OutCaps(C.Structure): _fields_ = InCaps._fields_[:4] + [('t', W.WORD), ('vo', W.WORD), ('n', W.WORD), ('c', W.WORD), ('s', W.DWORD)]
CB = C.WINFUNCTYPE(None, C.c_void_p, W.UINT, C.c_size_t, C.c_size_t, C.c_size_t)
mm.midiInOpen.argtypes = [C.POINTER(C.c_void_p), W.UINT, CB, C.c_size_t, W.DWORD]
mm.midiOutOpen.argtypes = [C.POINTER(C.c_void_p), W.UINT, C.c_void_p, C.c_size_t, W.DWORD]
for f in ('midiInStart', 'midiInStop', 'midiInClose', 'midiOutClose'): getattr(mm, f).argtypes = [C.c_void_p]
mm.midiOutShortMsg.argtypes = [C.c_void_p, W.DWORD]
def find(count, caps, struct_):
    for i in range(count()):
        c = struct_(); caps(i, C.byref(c), C.sizeof(c))
        if OTHER in c.name: return i
    sys.exit(f'no MIDI interface with "{OTHER}" in its name')
heard = queue.Queue()
@CB
def on_in(h, what, inst, a, b):
    if what == 0x3C3: heard.put((time.perf_counter(), a & 0xFFFFFF))   # MIM_DATA

server = subprocess.Popen([os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build-full', 'Release', 'mbox2usb.exe'), '--port', str(PORT)],
                          stdout=subprocess.PIPE, text=True, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
lines = []; ready = threading.Event()
def pump():
    for l in server.stdout:
        lines.append(l.rstrip()); print('   |', l.rstrip(), flush=True)
        if l.startswith('ready'): ready.set()
    ready.set()
threading.Thread(target=pump, daemon=True).start()
ready.wait(15)
if server.poll() is not None: sys.exit('mbox2usb stopped; is a program using the Mbox 2?')

s = socket.create_connection(('127.0.0.1', PORT)); s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
def read(n):
    d = b''
    while len(d) < n:
        x = s.recv(n - len(d))
        if not x: raise EOFError
        d += x
    return d
s.sendall(struct.pack('>HHI32s', 0x0111, 0x8003, 0, b'1-1')); head = read(8); check('imported', head[4:] == b'\0' * 4); read(312)
seq = 0; replies = {}; packets = queue.Queue(); lock = threading.Lock()
def submit(ep, in_, length, data=b'', setup=b'\0' * 8):
    global seq
    with lock:
        seq += 1; n = seq
        if ep == 0 or not in_: replies[n] = queue.Queue()
        s.sendall(struct.pack('>IIIIIIiiii', 1, n, 0x10001, in_, ep, 0, length, 0, 0, 0) + setup + data)
    return n
def receive():
    try:
        while True:
            cmd, n, _, _, _, status, actual = struct.unpack('>IIIIIii', read(28)); read(20)
            if n in replies:
                is_in = kinds.get(n); replies[n].put((status, read(actual) if is_in else b''))
            elif cmd == 3:
                d = read(actual); packets.put((time.perf_counter(), d)); submit(1, 1, 64)
    except (EOFError, OSError): pass
kinds = {}
def control(setup, length, in_=1):
    kinds[seq + 1] = in_; n = submit(0, in_, length, b'', setup); return replies[n].get(timeout=3)
threading.Thread(target=receive, daemon=True).start()
st, dev = control(bytes.fromhex('8006000100001200'), 18); check('device descriptor', st == 0 and len(dev) == 18)
st, conf = control(bytes.fromhex('800600020000ff00'), 255); check('configuration descriptor', st == 0 and len(conf) == conf[2] | conf[3] << 8, f'{len(conf)} bytes')
check('set configuration', control(bytes.fromhex('0009010000000000'), 0, 0)[0] == 0)
for _ in range(4): submit(1, 1, 64)

hi, ho = C.c_void_p(), C.c_void_p()
r1 = mm.midiInOpen(C.byref(hi), find(mm.midiInGetNumDevs, mm.midiInGetDevCapsW, InCaps), on_in, 0, 0x30000)
r2 = mm.midiOutOpen(C.byref(ho), find(mm.midiOutGetNumDevs, mm.midiOutGetDevCapsW, OutCaps), None, 0, 0)
mm.midiInStart(hi); check(f'{OTHER} opened', not (r1 or r2)); time.sleep(.6)

def notes(seed, n):   # channel 16, velocity 1: next to nothing if a synth is listening
    r = random.Random(seed); return [bytes([r.choice([0x9F, 0x8F]), r.randrange(128), 1]) for _ in range(n)]
def drain_packets():
    out = []
    while not packets.empty():
        t, d = packets.get(); out += [(t, d[i + 1:i + 4]) for i in range(0, len(d), 4)]
    return out
def drain_heard():
    out = []
    while not heard.empty(): t, a = heard.get(); out.append((t, a.to_bytes(3, 'little')))
    return [x for x in out if x[1][0] < 0xF0]
def report(name, sent, got):
    same = [m for _, m in got] == [m for _, m in sent]
    d = sorted((b[0] - a[0]) * 1000 for a, b in zip(sent, got)) if same else [0]
    check(name, same, f'{len(got)} of {len(sent)}, median {d[len(d) // 2]:.1f} ms, max {d[-1]:.1f} ms')
def send_in(list_):
    out = []
    for m in list_: out.append((time.perf_counter(), m)); mm.midiOutShortMsg(ho, int.from_bytes(m, 'little')); time.sleep(.004)
    return out
def send_out(list_, gap=.004):
    out = []
    for m in list_: out.append((time.perf_counter(), m)); submit(1, 0, 4, bytes([m[0] >> 4]) + m); time.sleep(gap)
    return out
try:
    drain_heard(); drain_packets()
    x = send_in(notes(1, 1000)); time.sleep(.3); report('MIDI In socket to the computer', x, drain_packets())
    x = send_out(notes(2, 1000)); time.sleep(.3); report('computer to the MIDI Out socket', x, drain_heard())
    res = {}
    a = threading.Thread(target=lambda: res.update(i=send_in(notes(3, 1000)))); b = threading.Thread(target=lambda: res.update(o=send_out(notes(4, 1000))))
    a.start(); b.start(); a.join(); b.join(); time.sleep(.3)
    report('both at once: in', res['i'], drain_packets()); report('both at once: out', res['o'], drain_heard())
    burst = notes(5, 600); before = len(replies)
    x = send_out(burst, 0); held = sum(q.empty() for q in replies.values()); time.sleep(1.5); report('600 notes at once', x, drain_heard())
    check('the computer had to wait during it', held > 0, f'{held} transfers held'); check('and nothing is held now', all(not q.empty() for n, q in replies.items() if n > before + 10 and not kinds.get(n) and n not in kinds))
finally:
    mm.midiInStop(hi); mm.midiInClose(hi); mm.midiOutClose(ho); s.close(); time.sleep(.2)
    import signal; server.send_signal(signal.CTRL_BREAK_EVENT)
    try: server.wait(6)
    except subprocess.TimeoutExpired: server.kill(); check('clean stop', False)
print('server exit code', server.returncode, '-', 'FAILED' if fails else 'all passed'); sys.exit(fails > 0)
