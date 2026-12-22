"""Finds winplay's counting pattern in a recording by mbox2usb --loopback --record.   usage: patterncheck.py FILE SEC"""
import sys
raw = open(sys.argv[1], 'rb').read(); n = int(float(sys.argv[2]) * 48000)
w = lambda i: (i & 0xFFFFFF).to_bytes(3, 'little') + (~i & 0xFFFFFF).to_bytes(3, 'little')
want = b''.join(w(i) for i in range(1, n + 1)); s = 0; runs = 0; bad = 0
while True:
    s = raw.find(want[:60], s)
    if s < 0: break
    runs += 1; got = raw[s:s + len(want)]; d = next((i for i in range(0, len(want), 6) if got[i:i + 6] != want[i:i + 6]), None); bad += d is not None
    print('ok    all %d frames in order' % n if d is None else 'FAIL  first difference at frame %d: %s instead of %s' % (d // 6, got[d:d + 12].hex(' '), want[d:d + 12].hex(' '))); s += 60
if not runs: print('FAIL  the pattern never arrived unchanged;', sum(1 for i in range(0, len(raw), 6) if any(raw[i:i + 6])), 'frames that are not silent')
sys.exit(bad > 0 or not runs)
