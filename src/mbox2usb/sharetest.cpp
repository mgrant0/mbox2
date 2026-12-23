// Checks the way between the ASIO driver and the program without a Mbox 2: sharetest [FRAMES HOST_MS TIMES]
// A clock stands in for the Mbox 2 and counts in the input. The "host" sends its input back, so every output sample must be the
// input from exactly buffer + ahead frames before. Then with a slow host, a stalled one, Windows' audio mixed in, and a lost Mbox 2.
// The real program can keep running.
#include <windows.h>
#include <timeapi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "asio/link.h"
#include "share.h"

using namespace mbox2::asio;

namespace {
constexpr int kTurnBytes = kSharedBlock * kSharedFrameBytes;

void Put(uint8_t* p, int32_t v) {
  for (int b = 0; b < 3; ++b) p[b] = static_cast<uint8_t>(v >> 8 * b);
}
int32_t Get(const uint8_t* p) { return static_cast<int32_t>(static_cast<uint32_t>(p[0]) << 8 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 24) >> 8; }

struct Host final : Engine::Client {
  double load_ms = 0;
  int64_t stall_at = -1, expected = 0, jumps = 0, wrong_spdif = 0;
  std::atomic<bool> lost{false};
  void Process(const uint8_t* input, const uint8_t* spdif, uint8_t* output, int frames, int64_t position, int64_t) override {
    if (position != expected) ++jumps;
    expected = position + frames;
    memcpy(output, input, static_cast<size_t>(frames) * kSharedFrameBytes);
    for (int i = 0; i < frames; ++i) {  // S/PDIF belongs to the same frames
      const int32_t n = Get(input + i * 6);
      if (Get(spdif + i * 6) != (n ^ 0x2AAAAA) || Get(spdif + i * 6 + 3) != (n ^ 0x155555)) ++wrong_spdif;
    }
    if (load_ms > 0) {
      LARGE_INTEGER f, a, b;
      QueryPerformanceFrequency(&f);
      QueryPerformanceCounter(&a);
      do QueryPerformanceCounter(&b);
      while (static_cast<double>(b.QuadPart - a.QuadPart) * 1000 / static_cast<double>(f.QuadPart) < load_ms);
    }
    if (stall_at >= 0 && position >= stall_at) stall_at = -1, Sleep(200);
  }
  void DeviceLost() override { lost = true; }
};

bool Case(const char* name, int frames, double load_ms, bool stall, int32_t windows, bool may_drop) {
  mbox2usb::Share share;
  Link link;
  Host host;
  host.load_ms = load_ms;
  host.stall_at = stall ? 24000 : -1;
  std::string error;
  if (!share.Start(128, 353, SharedMode(48000, true)) || !link.Open(frames, 48000, true, &host, &error)) {
    printf("FAIL  %s: %s\n", name, error.c_str());
    return false;
  }
  const int delay = link.input_latency(frames) + link.output_latency(frames) - 128 - 353;
  constexpr int kSeconds = 3;
  uint8_t input[kTurnBytes], spdif[kTurnBytes], output[kTurnBytes];
  int64_t right = 0, silent = 0, wrong = 0, last_wrong = -1;
  bool begun = false;
  LARGE_INTEGER f, t0, now;
  QueryPerformanceFrequency(&f);
  link.Start();
  QueryPerformanceCounter(&t0);
  int64_t frame = 0;
  // Like the engine: 48 frames every ms, a turn for each full 64.
  for (int ms = 1; ms <= kSeconds * 1000; ++ms) {
    do {
      Sleep(0);
      QueryPerformanceCounter(&now);
    } while ((now.QuadPart - t0.QuadPart) * 1000 < ms * f.QuadPart);
    while (frame + kSharedBlock <= ms * 48) {
      for (int i = 0; i < kSharedBlock; ++i) {
        Put(input + i * 6, static_cast<int32_t>(frame + i + 1));
        Put(input + i * 6 + 3, -static_cast<int32_t>(frame + i + 1));
        Put(spdif + i * 6, static_cast<int32_t>(frame + i + 1) ^ 0x2AAAAA);
        Put(spdif + i * 6 + 3, static_cast<int32_t>(frame + i + 1) ^ 0x155555);
        Put(output + i * 6, windows);
        Put(output + i * 6 + 3, windows);
      }
      share.Turn(input, spdif, output, 0, 0, 48000);
      for (int i = 0; i < kSharedBlock; ++i) {
        const int32_t left = Get(output + i * 6) - windows, sent = static_cast<int32_t>(frame + i + 1 - delay);
        const int32_t other = Get(output + i * 6 + 3) - windows;
        if (sent > 0 && left == sent && other == -sent) ++right, begun = true;
        else if (!left && !other) silent += begun;
        else ++wrong, last_wrong = frame + i;
      }
      frame += kSharedBlock;
    }
  }
  const auto stats = link.stats();
  share.Stop();
  for (int i = 0; i < 100 && !host.lost; ++i) Sleep(10);
  const bool ok = !wrong && !host.wrong_spdif && right > 48000 && host.lost && (may_drop || (!silent && !host.jumps && !stats.late_periods));
  printf("%s  %-34s delay %4d: %lld right, %lld silent, %lld wrong (last %lld); late %llu, skipped %llu, longest turn %.0f us%s\n", ok ? "ok  " : "FAIL", name, delay, right, silent, wrong,
         last_wrong, stats.late_periods, stats.input_dropped, stats.max_process_us, host.lost ? "" : "; loss not noticed");
  return ok;
}
}  // namespace

int main(int argc, char** argv) {
  timeBeginPeriod(1);
  SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
  bool ok = true;
  if (argc == 4) {
    for (int i = 0; i < std::atoi(argv[3]); ++i) ok &= Case("as asked", std::atoi(argv[1]), std::atof(argv[2]), false, 0, false);
    return ok ? 0 : 1;
  }
  ok &= Case("buffer 64", 64, 0, false, 0, false);
  ok &= Case("buffer 64, host 0.8 ms", 64, 0.8, false, 0, false);
  ok &= Case("buffer 128, host 1.8 ms", 128, 1.8, false, 0, false);
  ok &= Case("buffer 192", 192, 0, false, 0, false);
  ok &= Case("buffer 256, host 4 ms", 256, 4, false, 0, false);
  ok &= Case("buffer 2048", 2048, 0, false, 0, false);
  ok &= Case("buffer 128 with Windows' audio", 128, 0, false, 12345, false);
  ok &= Case("buffer 128, host stalls 200 ms", 128, 0, true, 0, true);
  ok &= Case("buffer 64, host stalls 200 ms", 64, 0, true, 0, true);
  return ok ? 0 : 1;
}
