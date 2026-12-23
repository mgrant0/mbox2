#!/usr/bin/env python3
"""Records the loopback device's count through Linux's own USB audio driver (root; WSL is fine), alone and while playing, and
checks that no frame is missing or changed.   usage: linuxrec.py path/to/mbox2usb [--high-speed]     RATE=44100 before it: at that rate"""
import ctypes as C, glob, os, subprocess, sys, threading, time
PORT = '3241'; USBIP = (sorted(glob.glob('/usr/lib/linux-tools/*/usbip')) or ['usbip'])[-1]; RATE = int(os.environ.get('RATE', 48000)); RAW = '/tmp/mbox2rec.raw'
a = C.CDLL('libasound.so.2'); a.snd_strerror.restype = C.c_char_p; fails = 0
for f in (a.snd_pcm_writei, a.snd_pcm_readi): f.restype = C.c_long; f.argtypes = [C.c_void_p, C.c_char_p, C.c_ulong]
def check(name, ok, note=''):
    global fails; fails += not ok; print(('ok    ' if ok else 'FAIL  ') + name, note, flush=True)
def run(*x): return subprocess.run(x, capture_output=True, text=True)
def pattern(first, n): return b''.join((i & 0xFFFFFF).to_bytes(3, 'little') + (~i & 0xFFFFFF).to_bytes(3, 'little') for i in range(first, first + n))
def stream(card, record, latency_us, device=0):
    h = C.c_void_p(); r = a.snd_pcm_open(C.byref(h), f'hw:{card},{device}'.encode(), int(record), 0)
    if r >= 0: r = a.snd_pcm_set_params(h, a.snd_pcm_format_value(b'S24_3LE'), 3, 2, RATE, 0, latency_us)
    if r < 0: raise OSError(a.snd_strerror(r).decode())
    return h
def capture(card, seconds, latency_us, device=0):
    h = stream(card, True, latency_us, device); n = int(RATE * seconds); buf = C.create_string_buffer(480 * 6); parts = []; at = xruns = 0; why = ''; a.snd_pcm_start(h); t = time.time()  # small reads don't start it
    while at < n and xruns < 20:
        r = a.snd_pcm_readi(h, buf, 480)
        if r < 0: xruns += 1; why = a.snd_strerror(int(r)).decode(); a.snd_pcm_prepare(h); a.snd_pcm_start(h); continue
        parts.append(buf.raw[:r * 6]); at += r
    t = time.time() - t; a.snd_pcm_close(h); return b''.join(parts), xruns, t, why
def play(card, data):
    h = stream(card, False, 40000)
    for i in range(0, len(data), 2880):
        if a.snd_pcm_writei(h, data[i:i + 2880], 480) < 0: a.snd_pcm_prepare(h)
    a.snd_pcm_drain(h); a.snd_pcm_close(h)
run('modprobe', 'vhci-hcd'); run('modprobe', 'snd-usb-audio'); played = pattern(1, RATE * 3)
for ppm in (0, 2000, -2000):
    server = subprocess.Popen([*sys.argv[1:], '--loopback', '--port', PORT, '--record', RAW, '--ppm', str(ppm)], stdout=subprocess.PIPE, text=True); time.sleep(.3)
    try:
        before = set(glob.glob('/dev/snd/pcmC*c')); run(USBIP, '--tcp-port', PORT, 'attach', '-r', '127.0.0.1', '-b', '1-1'); end = time.time() + 5
        while not set(glob.glob('/dev/snd/pcmC*c')) - before and time.time() < end: time.sleep(.05)
        new = sorted(set(glob.glob('/dev/snd/pcmC*c')) - before); check(f'recording device, clock {ppm:+} ppm', bool(new), ' '.join(new))
        if not new: break
        card = new[0].split('pcmC')[1].split('D')[0]; time.sleep(.2)
        for sec, lat, both in ((3, 40000, False), (1, 20000, False), (1, 100000, False), (4, 40000, True)):
            t = threading.Thread(target=play, args=(card, played + bytes(6 * 4800)))
            if both: t.start()
            got, xruns, took, why = capture(card, sec, lat)
            if both: t.join()
            first = int.from_bytes(got[:3], 'little'); n = len(got) // 6; same = got == pattern(first, n)
            check(f'{sec} s, {lat // 1000} ms buffer{", while playing" if both else ""}: {n} frames without a gap', same and not xruns and n >= RATE * sec, f'{xruns} overruns, {n / took:.0f} frames/s {why}')
            time.sleep(.2)
        both = {}; threads = [threading.Thread(target=lambda d=d: both.update({d: capture(card, 3, 40000, d)})) for d in (0, 1)]
        for t in threads: t.start()
        for t in threads: t.join()
        for d in (0, 1):   # S/PDIF has left and right swapped
            got, xruns, took, why = both[d]; x = got if not d else b''.join(got[i + 3:i + 6] + got[i:i + 3] for i in range(0, len(got), 6))
            check(f'both inputs at once: {("line", "S/PDIF")[d]}', x == pattern(int.from_bytes(x[:3], 'little'), len(x) // 6) and not xruns, f'{len(x) // 6} frames, {xruns} overruns {why}')
        port = [l.split()[1].rstrip(':') for l in run(USBIP, 'port').stdout.splitlines() if l.startswith('Port')]
        for p in port[-1:]: run(USBIP, 'detach', '-p', p)
        time.sleep(.5)
    finally:
        server.terminate(); out = server.communicate(timeout=5)[0]
    raw = open(RAW, 'rb').read(); check('what was played meanwhile arrived in order', played in raw)
    print('     ', [l for l in out.splitlines() if 'gaps' in l][-2:])
sys.exit(fails > 0)
