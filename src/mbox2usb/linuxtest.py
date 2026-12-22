#!/usr/bin/env python3
"""Plugs the loopback device into Linux (root; WSL is fine) and checks that MIDI comes back unchanged.
usage: linuxtest.py path/to/mbox2usb [--high-speed]"""
import glob, os, random, select, subprocess, sys, time

PORT = '3241'
# Ubuntu's /usr/bin/usbip is a wrapper that wants a package for the running kernel; any version's program works.
USBIP = (sorted(glob.glob('/usr/lib/linux-tools/*/usbip')) or ['usbip'])[-1]
def run(*a): return subprocess.run(a, capture_output=True, text=True)
def cards(): return set(glob.glob('/dev/snd/midiC*D*'))

def message(r):
    k = r.random()
    if k < .75:
        s = r.randrange(0x80, 0xF0); n = 1 if s & 0xE0 == 0xC0 else 2
        return bytes([s] + [r.randrange(128) for _ in range(n)])
    if k < .9: return bytes([0xF0] + [r.randrange(128) for _ in range(r.randrange(0, 200))] + [0xF7])
    return r.choice([b'\xf8', b'\xfe', b'\xf6', b'\xf1\x22', b'\xf2\x01\x02', b'\xf3\x05'])

def loop(fd, data, timeout=10):
    got = bytearray(); at = 0; end = time.time() + timeout
    while len(got) < len(data) and time.time() < end:
        r, w, _ = select.select([fd], [fd] if at < len(data) and at - len(got) < 2000 else [], [], .05)
        if w: at += os.write(fd, data[at:at + 256])
        if r: got += os.read(fd, 4096)
    if select.select([fd], [], [], .2)[0]: got += os.read(fd, 4096)
    return bytes(got)

run('modprobe', 'vhci-hcd'); run('modprobe', 'snd-usb-audio')
server = subprocess.Popen([*sys.argv[1:], '--loopback', '--port', PORT]); time.sleep(.3)
fails = 0
def check(name, ok, note=''):
    global fails; fails += not ok; print(('ok    ' if ok else 'FAIL  ') + name, note, flush=True)
try:
    listing = run(USBIP, '--tcp-port', PORT, 'list', '-r', '127.0.0.1').stdout
    check('listed', '1209:0003' in listing)
    for turn in range(3):
        before = cards()
        a = run(USBIP, '--tcp-port', PORT, 'attach', '-r', '127.0.0.1', '-b', '1-1')
        end = time.time() + 5
        while not cards() - before and time.time() < end: time.sleep(.05)
        new = sorted(cards() - before); check(f'attach {turn + 1}', bool(new), (a.stderr.strip() + ' ' + ' '.join(new)).strip())
        if not new: break
        if turn == 0:
            card = new[0].split('midiC')[1].split('D')[0]
            usb = os.path.realpath(f'/sys/class/sound/card{card}/device')
            names = [open(f).read().strip() for f in (usb + '/../product', usb + '/interface', f'/sys/class/sound/card{card}/id') if os.path.exists(f)]
            check('name', 'Mbox 2' in names, str(names))
            second = run(USBIP, '--tcp-port', PORT, 'attach', '-r', '127.0.0.1', '-b', '1-1')
            check('second attach refused', second.returncode != 0)
        fd = os.open(new[0], os.O_RDWR | os.O_NONBLOCK); time.sleep(.1)
        r = random.Random(turn); data = b''.join(message(r) for _ in range(3000)); t = time.time()
        got = loop(fd, data); check('3000 messages back unchanged', got == data, f'{len(got)}/{len(data)} bytes, {time.time() - t:.2f} s')
        if got != data:
            i = next((i for i, (x, y) in enumerate(zip(got, data)) if x != y), min(len(got), len(data)))
            print('   first difference at', i, 'sent', data[max(0, i - 4):i + 8].hex(' '), 'got', got[max(0, i - 4):i + 8].hex(' '))
        delays = []
        for k in range(200):
            t = time.perf_counter(); os.write(fd, bytes([0x90, k % 128, 1])); select.select([fd], [], [], 1); os.read(fd, 64)
            delays.append((time.perf_counter() - t) * 1000)
        delays.sort(); print(f'      there and back: median {delays[100]:.2f} ms, max {delays[-1]:.2f} ms')
        os.close(fd)
        port = [l.split()[1].rstrip(':') for l in run(USBIP, 'port').stdout.splitlines() if l.startswith('Port')]
        for p in port[-1:]: run(USBIP, 'detach', '-p', p)
        end = time.time() + 5
        while cards() - before and time.time() < end: time.sleep(.05)
        check(f'detach {turn + 1}', not cards() - before); time.sleep(.3)
finally:
    server.terminate(); server.wait(5)
print('server exit code', server.returncode)
print(run('bash', '-c', "dmesg | tail -40 | grep -i 'usb\\|vhci\\|midi\\|error' | tail -14").stdout)
sys.exit(fails > 0)
