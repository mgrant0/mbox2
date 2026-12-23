"""Plays notes on a connected instrument, and with a recording of them checks that every one arrived.
usage: notes.py play PORT [lead seconds]     8 notes, one every 0.6 s, on the MIDI port with PORT in its name
       notes.py check FILE.wav               asiotest's recording: pitch and level of each note on both inputs"""
import ctypes as C, math, struct, sys, time, wave
NOTES = [60, 62, 64, 65, 67, 69, 71, 72]
if sys.argv[1] == "play":
    mm = C.WinDLL("winmm")
    class Caps(C.Structure): _fields_ = [("m", C.c_ushort), ("p", C.c_ushort), ("v", C.c_uint), ("name", C.c_wchar * 32), ("rest", C.c_byte * 40)]
    for port in range(mm.midiOutGetNumDevs()):
        caps = Caps(); mm.midiOutGetDevCapsW(C.c_size_t(port), C.byref(caps), C.sizeof(caps))
        if sys.argv[2] in caps.name: break
    else: sys.exit("no such MIDI port")
    out = C.c_void_p()
    if mm.midiOutOpen(C.byref(out), port, None, None, 0): sys.exit("the MIDI port can't be opened")
    time.sleep(float(sys.argv[3]) if len(sys.argv) > 3 else 0)
    try:
        for n in NOTES:
            mm.midiOutShortMsg(out, 0x500090 | n << 8); time.sleep(.45); mm.midiOutShortMsg(out, 0x80 | n << 8); time.sleep(.15)
    finally: mm.midiOutShortMsg(out, 0x7BB0); mm.midiOutClose(out)
    sys.exit()
w = wave.open(sys.argv[2]); rate = w.getframerate(); data = struct.unpack("<%dh" % (w.getnframes() * 2), w.readframes(w.getnframes()))
def level(x): return 20 * math.log10(max(1e-6, math.sqrt(sum(v * v for v in x) / len(x)) / 32768))
def strength(x, f):  # Goertzel
    k = 2 * math.cos(2 * math.pi * f / rate); a = b = 0.0
    for v in x: a, b = v + k * a - b, a
    return a * a + b * b - k * a * b
bad = False
for channel in (0, 1):
    x = data[channel::2]; block = rate // 50; loud = [level(x[i:i + block]) for i in range(0, len(x) - block, block)]
    top = max(loud); start = next(i for i, v in enumerate(loud) if v > top - 25) * block; found = []
    for n in range(len(NOTES)):
        part = x[start + int((n * .6 + .1) * rate):start + int((n * .6 + .4) * rate)]
        if len(part) < rate // 4: break
        found.append(max(range(24, 97), key=lambda m: sum(strength(part, 440 * 2 ** ((m - 69) / 12) * h) for h in (1, 2, 3))))
    steps = [(b - a) % 12 for a, b in zip(found, found[1:])]; want = [b - a for a, b in zip(NOTES, NOTES[1:])]
    ok = steps == want; bad |= not ok
    print(("ok    " if ok else "FAIL  ") + "input %d: notes %s, loudest %.1f dB rms, start of the recording %.1f dB" % (channel + 1, found, top, loud[1]))
sys.exit(bad)
