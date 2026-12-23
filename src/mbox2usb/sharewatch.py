"""Watches one connected music program in the memory the ASIO driver and mbox2usb share (src/mbox2full/asio/shared.h), read-only: sharewatch.py [SECONDS] [NUMBER, 0 to 7: the first that runs]
Tells who is behind when sound drops out. "spare" is how much of the ASIO output was still waiting: at 0 the music program was late."""
import mmap, struct, sys, time

seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 30
RING = 16384 * 6; ONE = 40 + RING; m = mmap.mmap(-1, 64 + 2 * RING + 8 * ONE, "Local\\Mbox2Usb-asio-memory-4", access=mmap.ACCESS_READ)
running = [i for i in range(8) if struct.unpack_from("<I", m, 64 + 2 * RING + i * ONE + 4)[0]]
n = int(sys.argv[2]) if len(sys.argv) > 2 else (running or [0])[0]; print("connected and running:", running, "- watching", n)
def read():
    v = struct.unpack_from("<IIiIiiqQQQ", m, 0) + struct.unpack_from("<iIqqIIQ", m, 64 + 2 * RING + n * ONE)
    return dict(zip("alive switching mode session in_lat out_lat position measured late gaps wanted running begin end since unused dry".split(), v))
first = last = read()
print("since the Mbox 2 connected: music program too late %(dry)d, USB output late %(late)d, USB input lost %(gaps)d; ASIO running %(running)d; mode %(mode)d, really %(measured)d Hz" % first)
start = time.perf_counter(); moved = start; spares = []; worst = 0
while (now := time.perf_counter()) - start < seconds:
    s = read()
    if s["position"] != last["position"]:
        worst = max(worst, now - moved); moved = now
        if s["running"]: spares.append(s["end"] - s["position"])
    for k, name in (("dry", "music program too late"), ("late", "USB output late"), ("gaps", "USB input lost")):
        if s[k] != last[k]: print("%6.2f s  %s: +%d" % (now - start, name, s[k] - last[k]))
    last = s
    time.sleep(0.0003)
print("in %.0f s: too late %d, USB late %d, lost %d; longest gap between turns %.1f ms" % (seconds, last["dry"] - first["dry"], last["late"] - first["late"], last["gaps"] - first["gaps"], worst * 1000))
if spares:
    spares.sort(); print("spare frames: least %d, 1%% %d, median %d" % (spares[0], spares[len(spares) // 100], spares[len(spares) // 2]))
