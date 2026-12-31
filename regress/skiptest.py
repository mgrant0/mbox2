#!/usr/bin/env python3
"""Windows sometimes skips a turn: it sends the next 10 ms only once everything it sent was played. That must not be heard.
It can also stay one transfer short from then on, and be late after that: the driver has to have its reserve back by then.
usage: skiptest.py path/to/mbox2usb"""
import os, socket, struct, subprocess, sys, tempfile, time
PORT = 3248; RAW = os.path.join(tempfile.gettempdir(), 'mbox2skip.raw'); fails = 0; seq = 0
def check(name, ok, note=''):
    global fails; fails += not ok; print(('ok    ' if ok else 'FAIL  ') + name, note, flush=True)
def get(n):
    d = b''
    while len(d) < n:
        x = s.recv(n - len(d))
        if not x: raise EOFError
        d += x
    return d
def control(setup):
    global seq; seq += 1
    s.sendall(struct.pack('>5I', 1, seq, 0x10001, 0, 0) + struct.pack('>IiIiI', 0, 0, 0, -1, 1) + setup); assert get(48)[20:24] == bytes(4)
def piece(first):  # 10 ms; every frame has its number
    global seq; seq += 1
    data = b''.join((n + 1).to_bytes(3, 'little') * 2 for n in range(first, first + 480))
    s.sendall(struct.pack('>5I', 1, seq, 0x10001, 0, 2) + struct.pack('>IiIiI', 0, len(data), 0, 10, 1) + bytes(8) + data + b''.join(struct.pack('>4I', 288 * i, 288, 0, 0) for i in range(10)))
def stream(first, pieces, skip):  # returns how many turns were skipped
    control(b'\x01\x0b\x01\0\x01\0\0\0'); piece(first); piece(first + 480); sent = 2; skipped = 0; waiting = 2
    while sent < pieces:
        get(48 + 160); waiting -= 1
        if skip and sent % 10 == 0 and waiting: skipped += 1; continue  # nothing for this one: both come after the last
        while waiting < 2 and sent < pieces: piece(first + 480 * sent); sent += 1; waiting += 1
    for _ in range(waiting): get(48 + 160)
    time.sleep(.05); control(b'\x01\x0b\0\0\x01\0\0\0'); return skipped
def short(first, pieces):  # one transfer less from the 100th on, and 14 ms late every 50th; returns how often
    control(b'\x01\x0b\x01\0\x01\0\0\0'); piece(first); piece(first + 480); sent = 2; late = 0
    while sent < pieces:
        get(48 + 160)
        if sent == 100: get(48 + 160)
        if sent > 100 and sent % 50 == 0:
            late += 1; end = time.perf_counter() + .014
            while time.perf_counter() < end: pass  # sleep() can take twice as long
        piece(first + 480 * sent); sent += 1
    get(48 + 160); time.sleep(.05); control(b'\x01\x0b\0\0\x01\0\0\0'); return late
p = subprocess.Popen([sys.argv[1], '--loopback', '--port', str(PORT), '--record', RAW], stdout=subprocess.PIPE, text=True); time.sleep(.5)
try:
    s = socket.create_connection(('127.0.0.1', PORT)); s.settimeout(3); s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    s.sendall(struct.pack('>HHI', 0x111, 0x8003, 0) + b'1-1'.ljust(32, b'\0')); assert get(8)[4:] == bytes(4), 'in use'
    get(312); control(b'\0\x09\x01\0\0\0\0\0')
    t = time.time(); stream(0, 200, False); steady = time.time() - t; skips = stream(100000, 800, True); lates = short(1000000, 800); s.close(); time.sleep(.3)
finally:
    p.terminate(); p.wait(8)
with open(RAW, 'rb') as f: raw = f.read()
os.remove(RAW); heard = [int.from_bytes(raw[i:i + 3], 'little') for i in range(0, len(raw) - 5, 6)]
def look(name, first, pieces, note=''):
    at = [i for i, v in enumerate(heard) if first < v <= first + 480 * pieces]
    if not at: check(name, False, 'nothing heard'); return
    silent = sum(1 for v in heard[at[0]:at[-1]] if v == 0); whole = [heard[i] for i in at] == list(range(first + 1, first + 480 * pieces + 1))
    check(name, whole and not silent, f'{silent / 48:.1f} ms of silence in it, {len(at)} of {480 * pieces} frames{note}')
look('every turn taken', 0, 200, f', {steady:.2f} s'); look('with turns skipped', 100000, 800, f', {skips} skipped'); look('one transfer short, and late', 1000000, 800, f', {lates} times late')
sys.exit(fails > 0)
