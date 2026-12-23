#!/usr/bin/env python3
"""A computer that stops reading must not hold up the Mbox 2's audio.   usage: stalltest.py path/to/mbox2usb
Records from the loopback device, then reads nothing any more. Its clock has to go on, the connection has to end by itself, and the
next one has to work."""
import os, socket, struct, subprocess, sys, tempfile, time
PORT = 3249; RAW = os.path.join(tempfile.gettempdir(), 'mbox2stall.raw'); fails = 0
def check(name, ok, note=''):
    global fails; fails += not ok; print(('ok    ' if ok else 'FAIL  ') + name, note, flush=True)
def get(s, n):
    d = b''
    while len(d) < n:
        x = s.recv(n - len(d))
        if not x: raise EOFError
        d += x
    return d
seq = 0
def submit(s, ep, into, length, setup=bytes(8), packets=()):
    global seq; seq += 1
    s.sendall(struct.pack('>5I', 1, seq, 0x10001, into, ep) + struct.pack('>IiIiI', 0, length, 0, len(packets) or -1, 1) + setup + b''.join(struct.pack('>4I', 294 * i, 294, 0, 0) for i in range(len(packets))))
def attach():
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096); s.connect(('127.0.0.1', PORT)); s.settimeout(3)
    s.sendall(struct.pack('>HHI', 0x111, 0x8003, 0) + b'1-1'.ljust(32, b'\0')); assert get(s, 8)[4:] == bytes(4), 'in use'
    get(s, 312)
    for setup in (b'\0\x09\x01\0\0\0\0\0', b'\x01\x0b\x01\0\x02\0\0\0', b'\x01\x0b\x01\0\x04\0\0\0'): submit(s, 0, 0, 0, setup); assert get(s, 48)[20:24] == bytes(4)
    return s
p = subprocess.Popen([sys.argv[1], '--loopback', '--port', str(PORT), '--record', RAW], stdout=subprocess.PIPE, text=True); time.sleep(.5)
try:
    s = attach()
    for i in range(1500): submit(s, 3 + i % 2, 1, 2940, packets=range(10))
    get(s, 48 + 2880); time.sleep(1); sizes = []; end = None; t0 = time.time()
    while time.time() - t0 < 9:
        sizes.append((time.time(), os.path.getsize(RAW))); time.sleep(.25)
        if end is None:
            try: n = attach(); end = time.time() - t0; submit(n, 3, 1, 2940, packets=range(10)); check('the next connection records', len(get(n, 48 + 2880 + 160)) > 0, f'{end + 1:.1f} s after reading stopped'); n.close()
            except (AssertionError, OSError, EOFError): pass
    if end is None: check('the next connection records', False, 'the old one never ended')
    slow = min((b[1] - a[1]) / 6 / (b[0] - a[0]) for a, b in zip(sizes, sizes[4:]))
    check('the clock went on meanwhile', slow > 40000, f'slowest second: {slow:.0f} frames/s')
finally:
    p.terminate()
    try: out = p.communicate(timeout=8)[0]; check('and it ended when asked to', True)
    except subprocess.TimeoutExpired: p.kill(); check('and it ended when asked to', False); out = ''
    print('     ', [l for l in out.splitlines() if 'plugged' in l or 'read' in l])
sys.exit(fails > 0)
