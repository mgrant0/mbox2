#!/usr/bin/env python3
"""Plays a counting pattern to the loopback device through Linux's own USB audio driver (root; WSL is fine) and checks that
every frame came out once, in order and at the speed of the device's clock.   usage: linuxplay.py path/to/mbox2usb [--high-speed]     RATE=44100 before it: at that rate"""
import ctypes as C, glob, os, subprocess, sys, time
PORT = '3241'; USBIP = (sorted(glob.glob('/usr/lib/linux-tools/*/usbip')) or ['usbip'])[-1]; RATE = int(os.environ.get('RATE', 48000)); RAW = '/tmp/mbox2play.raw'
a = C.CDLL('libasound.so.2'); a.snd_strerror.restype = C.c_char_p; a.snd_pcm_writei.restype = C.c_long; a.snd_pcm_writei.argtypes = [C.c_void_p, C.c_char_p, C.c_ulong]
a.snd_pcm_format_value.restype = C.c_int; fails = 0
def check(name, ok, note=''):
    global fails; fails += not ok; print(('ok    ' if ok else 'FAIL  ') + name, note, flush=True)
def run(*x): return subprocess.run(x, capture_output=True, text=True)
def pattern(first, n):  # left counts up from 1, right is its complement: never silence, and any slip shows
    return b''.join((i & 0xFFFFFF).to_bytes(3, 'little') + (~i & 0xFFFFFF).to_bytes(3, 'little') for i in range(first, first + n))
def play(card, first, seconds, latency_us):
    h = C.c_void_p(); r = a.snd_pcm_open(C.byref(h), f'hw:{card},0'.encode(), 0, 0)
    if r < 0: return a.snd_strerror(r).decode(), 0
    r = a.snd_pcm_set_params(h, a.snd_pcm_format_value(b'S24_3LE'), 3, 2, RATE, 0, latency_us)
    if r < 0: a.snd_pcm_close(h); return a.snd_strerror(r).decode(), 0
    n = int(RATE * seconds); data = pattern(first, n) + bytes(6 * 4800); n += 4800  # Linux cuts off the last few ms when a program stops
    xruns = 0; at = 0; t = time.time()
    while at < n:
        m = min(480, n - at); w = a.snd_pcm_writei(h, data[at * 6:(at + m) * 6], m)
        if w < 0: xruns += 1; a.snd_pcm_prepare(h); continue
        at += w
    a.snd_pcm_drain(h); t = time.time() - t; a.snd_pcm_close(h); return ('' if not xruns else f'{xruns} underruns'), t
run('modprobe', 'vhci-hcd'); run('modprobe', 'snd-usb-audio')
for ppm in (0, 2000, -2000):
    server = subprocess.Popen([*sys.argv[1:], '--loopback', '--port', PORT, '--record', RAW, '--ppm', str(ppm)], stdout=subprocess.PIPE, text=True); time.sleep(.3)
    try:
        before = set(glob.glob('/dev/snd/pcmC*p')); run(USBIP, '--tcp-port', PORT, 'attach', '-r', '127.0.0.1', '-b', '1-1'); end = time.time() + 5
        while not set(glob.glob('/dev/snd/pcmC*p')) - before and time.time() < end: time.sleep(.05)
        new = sorted(set(glob.glob('/dev/snd/pcmC*p')) - before); check(f'playback device, clock {ppm:+} ppm', bool(new), ' '.join(new))
        if not new: break
        card = new[0].split('pcmC')[1].split('D')[0]; time.sleep(.2); times = []; lengths = [(5, 40000), (1, 20000), (1, 100000)] if ppm else [(5, 40000), (1, 10000), (1, 20000), (1, 100000)]
        for k, (sec, lat) in enumerate(lengths): times.append((sec, lat) + play(card, 1 + k * 1000000, sec, lat)); time.sleep(.3)
        port = [l.split()[1].rstrip(':') for l in run(USBIP, 'port').stdout.splitlines() if l.startswith('Port')]
        for p in port[-1:]: run(USBIP, 'detach', '-p', p)
        time.sleep(.5)
    finally:
        server.terminate(); out = server.communicate(timeout=5)[0]
    raw = open(RAW, 'rb').read(); frames = [raw[i:i + 6] for i in range(0, len(raw), 6)]; z = bytes(6)
    for k, (sec, lat, note, t) in enumerate(times):
        f0 = 1 + k * 1000000; n = RATE * sec; first = pattern(f0, 1)
        try: s = frames.index(first)
        except ValueError: check(f'{sec} s, {lat // 1000} ms buffer', False, note or 'never arrived'); continue
        want = pattern(f0, n); same = raw[s * 6:(s + n) * 6] == want
        bad = '' if same else 'first difference at frame %d' % next((i for i in range(n) if raw[(s + i) * 6:(s + i) * 6 + 6] != want[i * 6:i * 6 + 6]), -1)
        check(f'{sec} s, {lat // 1000} ms buffer: all {n} frames in order', same and not note, f'{note} {bad} took {t:.3f} s'.strip())
    print('     ', ' | '.join(l for l in out.splitlines() if 'gaps' in l)[-200:])
print(run('bash', '-c', "dmesg | tail -60 | grep -i 'snd\\|audio\\|1209\\|cannot\\|invalid' | tail -8").stdout); sys.exit(fails > 0)
