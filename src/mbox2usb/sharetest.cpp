// Checks the way between the ASIO driver and the program without a Mbox 2: sharetest [FRAMES HOST_MS TIMES | pauses 0 | pauses 1 | together | deadline]
// A clock stands in for the Mbox 2 and counts in the input. The "host" sends its input back, so every output sample must be the
// input from exactly buffer + ahead frames before. Then with a slow host, a stalled one, Windows' audio mixed in, and a lost Mbox 2.
// Then several programs at once, and what happens when they want different things. The real program can keep running.
#include <windows.h>
#include <timeapi.h>
#include <avrt.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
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

struct Host final : StreamClient {
  double load_ms = 0;
  int32_t level = 0;  // sent instead of the input
  int64_t stall_at = -1, expected = 0, jumps = 0, wrong_spdif = 0;
  std::atomic<bool> lost{false};
  void Process(const uint8_t* input, const uint8_t* spdif, uint8_t* output, int frames, int64_t position, int64_t) override {
    if (position != expected) ++jumps;
    expected = position + frames;
    memcpy(output, input, static_cast<size_t>(frames) * kSharedFrameBytes);
    for (int i = 0; level && i < frames * 2; ++i) Put(output + i * 3, level);
    for (int i = 0; spdif && i < frames; ++i) {  // S/PDIF belongs to the same frames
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

// With burst_ms, that much comes at once right after the start, before the host's thread is awake. Three buffers make it skip.
// With pause_ms, the clock stops that long four times a second and then catches up at once, as Windows' USB does.
bool Case(const char* name, int frames, double load_ms, bool stall, int32_t windows, bool may_drop, int pause_ms = 0, bool wait = true, int burst_ms = 0) {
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
  t0.QuadPart -= burst_ms * f.QuadPart / 1000;
  int64_t frame = 0;
  // Like the engine: 48 frames every ms, a turn for each full 64.
  for (int ms = 1, held = 0; ms <= kSeconds * 1000; ++ms) {
    if (pause_ms && ms % 250 == 0) held = ms + pause_ms;
    do {
      Sleep(0);
      QueryPerformanceCounter(&now);
    } while ((now.QuadPart - t0.QuadPart) * 1000 < std::max(ms, held) * f.QuadPart);
    // The Mbox 2 has 7 ms of output left when a turn is on time.
    const int64_t deadline = (t0.QuadPart / f.QuadPart + ms / 1000) * 1'000'000'000 + t0.QuadPart % f.QuadPart * 1'000'000'000 / f.QuadPart + (ms % 1000 + 7) * 1'000'000LL;
    while (frame + kSharedBlock <= ms * 48) {
      for (int i = 0; i < kSharedBlock; ++i) {
        Put(input + i * 6, static_cast<int32_t>(frame + i + 1));
        Put(input + i * 6 + 3, -static_cast<int32_t>(frame + i + 1));
        Put(spdif + i * 6, static_cast<int32_t>(frame + i + 1) ^ 0x2AAAAA);
        Put(spdif + i * 6 + 3, static_cast<int32_t>(frame + i + 1) ^ 0x155555);
        Put(output + i * 6, windows);
        Put(output + i * 6 + 3, windows);
      }
      share.Turn(input, spdif, output, 0, 0, 48000, wait ? deadline : 0);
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

// Four programs with different buffers: the output must be the sum of what each sends, at each one's own delay. One of them stalls
// for 200 ms after a second, another one leaves after two: the others must not notice.
bool Together() {
  constexpr int kHosts = 4, kFrames[kHosts] = {64, 256, 128, 1024}, kStalls = 2, kLeaves = 1;
  mbox2usb::Share share;
  Link links[kHosts];
  Host hosts[kHosts];
  std::string error;
  bool ok = share.Start(0, 0, SharedMode(48000, true));
  int delay[kHosts];
  for (int h = 0; h < kHosts; ++h) {
    if (!links[h].Open(kFrames[h], 48000, true, &hosts[h], &error)) {
      printf("FAIL  program %d: %s\n", h, error.c_str());
      return false;
    }
    delay[h] = links[h].input_latency(kFrames[h]) + links[h].output_latency(kFrames[h]);
  }
  hosts[kStalls].stall_at = 48000;
  for (Link& link : links) link.Start();
  uint8_t input[kTurnBytes], spdif[kTurnBytes], output[kTurnBytes];
  int64_t right = 0, without = 0, wrong = 0, last_wrong = -1;
  LARGE_INTEGER f, t0, now;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&t0);
  std::thread leaver;
  int64_t frame = 0;
  for (int ms = 1; ms <= 3000; ++ms) {
    do {
      Sleep(0);
      QueryPerformanceCounter(&now);
    } while ((now.QuadPart - t0.QuadPart) * 1000 < ms * f.QuadPart);
    if (ms == 2000) leaver = std::thread([&] { links[kLeaves].Close(); });
    while (frame + kSharedBlock <= ms * 48) {
      for (int i = 0; i < kSharedBlock; ++i) {
        const int32_t n = static_cast<int32_t>(frame + i + 1);
        Put(input + i * 6, n);
        Put(input + i * 6 + 3, -n);
        Put(spdif + i * 6, n ^ 0x2AAAAA);
        Put(spdif + i * 6 + 3, n ^ 0x155555);
      }
      memset(output, 0, sizeof output);
      share.Turn(input, spdif, output, 0, 0, 48000);
      for (int i = 0; i < kSharedBlock; ++i) {
        const int64_t at = frame + i;
        const int32_t left = Get(output + i * 6), other = Get(output + i * 6 + 3);
        int32_t sum = 0, part[kHosts];
        for (int h = 0; h < kHosts; ++h) sum += part[h] = std::max(0, static_cast<int32_t>(at + 1 - delay[h]));
        const bool may_stall = at >= 48000 && at < 48000 + 14400, may_leave = at >= 95000;
        if (other != -left) ++wrong, last_wrong = at;
        else if (left == sum) ++right;
        else if ((may_stall && left == sum - part[kStalls]) || (may_leave && left == sum - part[kLeaves])) ++without;
        else ++wrong, last_wrong = at;
      }
      frame += kSharedBlock;
    }
  }
  leaver.join();
  for (int h = 0; h < kHosts; ++h) {
    if (h == kLeaves) continue;
    const auto stats = links[h].stats();
    if (h != kStalls && (stats.late_periods || stats.input_dropped || hosts[h].jumps)) ok = false;
    if (hosts[h].wrong_spdif) ok = false;
  }
  ok = ok && !wrong && right > 80000 && without > 40000;
  printf("%s  four programs at once: %lld right, %lld without the stalled or closed one, %lld wrong (last %lld)\n", ok ? "ok  " : "FAIL", right, without, wrong, last_wrong);
  return ok;
}

// Windows and one program are loud together, another one cancels that: only what is left at the end may be limited.
bool Loud() {
  constexpr int32_t kLoud = 6700000;
  mbox2usb::Share share;
  Link plus, minus;
  Host up, down;
  up.level = kLoud;
  down.level = -kLoud;
  std::string error;
  if (!share.Start(0, 0, SharedMode(48000, false)) || !plus.Open(64, 48000, false, &up, &error) || !minus.Open(64, 48000, false, &down, &error)) {
    printf("FAIL  loud programs: %s\n", error.c_str());
    return false;
  }
  plus.Start();
  minus.Start();
  uint8_t none[kTurnBytes] = {}, output[kTurnBytes];
  const auto run = [&](int32_t want) {
    int right = 0;
    for (int turn = 0; turn < 200; ++turn, Sleep(1)) {
      for (int i = 0; i < kTurnBytes; i += 3) Put(output + i, kLoud);
      share.Turn(none, nullptr, output, 0, 0, 48000);
      bool all = true;
      for (int i = 0; i < kTurnBytes; i += 3) all &= Get(output + i) == want;
      right = all ? right + 1 : 0;  // once it has settled
    }
    return right > 100;
  };
  const bool cancelled = run(kLoud);
  minus.Close();
  const bool limited = run(0x7fffff);
  printf("%s  loud programs that cancel each other\n%s  loud programs that don't\n", cancelled ? "ok  " : "FAIL", limited ? "ok  " : "FAIL");
  return cancelled && limited;
}

// A session with troubles, then a new one: a driver that starts before its first turn mustn't count from the old numbers.
bool Fresh() {
  mbox2usb::Share share;
  Link link;
  Host host;
  std::string error;
  uint8_t none[kTurnBytes] = {}, output[kTurnBytes] = {};
  share.Start(0, 0, SharedMode(48000, false));
  share.Turn(none, none, output, 7, 9, 48000);
  share.Switching();
  share.Start(0, 0, SharedMode(48000, false));
  const bool opened = link.Open(64, 48000, false, &host, &error);
  if (opened) link.Start();
  share.Turn(none, none, output, 0, 0, 48000);
  const StreamStats stats = opened ? link.stats() : StreamStats{};
  const bool ok = opened && !stats.late_periods && !stats.capture_gaps;
  printf("%s  a new session counts troubles from 0\n", ok ? "ok  " : "FAIL");
  return ok;
}

// The program's side of a change of mode, as in bridge.cpp.
bool Agree() {
  bool all = true;
  const auto check = [&all](const char* name, bool ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", name);
    all &= ok;
  };
  mbox2usb::Share share;
  Link a, b, c;
  Host ha, hb, hc;
  std::string error;
  int mode = SharedMode(48000, false);
  share.Start(0, 0, mode);
  std::atomic<bool> quit{false};
  std::thread program([&] {
    uint8_t none[kTurnBytes] = {}, out[kTurnBytes];
    for (; !quit; Sleep(1)) {
      if (const int wanted = share.Wanted(0); wanted && wanted != mode) {
        share.Switching();
        Sleep(50);
        share.Start(0, 0, mode = wanted);
      }
      memset(out, 0, sizeof out);
      share.Turn(none, none, out, 0, 0, 48000);
    }
  });
  check("nobody: any rate", a.OtherRate() == 0);
  check("the first program picks 44.1 kHz", a.Open(128, 44100, false, &ha, &error) && b.OtherRate() == 44100 && a.OtherRate() == 0);
  a.Start();
  check("another at 48 kHz is refused", !b.Open(64, 48000, false, &hb, &error) && error.find("44.1 kHz") != std::string::npos);
  check("another at 44.1 kHz isn't", b.Open(64, 44100, false, &hb, &error));
  b.Start();
  Sleep(300);
  check("and the first goes on", !ha.lost && a.stats().callbacks > 10 && b.stats().callbacks > 10);
  check("one switches S/PDIF on", c.Open(64, 44100, true, &hc, &error));
  for (int i = 0; i < 200 && !(ha.lost && hb.lost); ++i) Sleep(10);
  check("the others are told", ha.lost && hb.lost && !hc.lost);
  check("and connect again", (ha.lost = hb.lost = false, a.Open(128, 44100, true, &ha, &error)) && b.Open(64, 44100, true, &hb, &error));
  Sleep(300);
  check("without disturbing it", !ha.lost && !hb.lost && !hc.lost);
  a.Close();
  b.Close();
  c.Close();
  check("then 48 kHz is possible", a.Open(128, 48000, false, &ha, &error));
  a.Close();
  std::vector<std::unique_ptr<Link>> many;
  for (int i = 0; i < kSharedClients; ++i) many.push_back(std::make_unique<Link>()), all &= many.back()->Open(64, 48000, false, &ha, &error);
  check("eight at most", !a.Open(64, 48000, false, &hb, &error) && error.find("Too many") != std::string::npos);
  many.clear();
  HANDLE taken = CreateEventW(nullptr, FALSE, FALSE, nullptr), let_go = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  std::thread other([&] {  // ends without giving the lock back, like a program that crashes
    WaitForSingleObject(CreateMutexW(nullptr, FALSE, kSharedLock), INFINITE);
    SetEvent(taken);
    WaitForSingleObject(let_go, INFINITE);
  });
  WaitForSingleObject(taken, INFINITE);
  check("while another one is connecting: refused", !a.Open(64, 48000, false, &ha, &error) && error.find("just connecting") != std::string::npos);
  SetEvent(let_go);
  other.join();
  check("but not if that one crashed", a.Open(64, 48000, false, &ha, &error));
  a.Close();
  quit = true;
  program.join();
  return all;
}

// How long after its deadline a turn ends that waited in vain for a program: every bit of that brings the Mbox 2 closer to running dry.
bool Deadline(int times) {
  mbox2usb::Share share;
  if (!share.Start(128, 353, 48000)) return false;
  const HANDLE memory = OpenFileMappingW(FILE_MAP_WRITE | FILE_MAP_READ, FALSE, kSharedMemory);
  auto* shared = memory ? static_cast<Shared*>(MapViewOfFile(memory, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Shared))) : nullptr;
  if (!shared) return false;
  LARGE_INTEGER f, t;
  QueryPerformanceFrequency(&f);
  const auto now = [&] { QueryPerformanceCounter(&t); return static_cast<int64_t>(static_cast<double>(t.QuadPart) * 1e9 / static_cast<double>(f.QuadPart)); };
  DWORD index = 0;
  const HANDLE pro = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);  // as the engine's thread
  uint8_t input[kTurnBytes] = {}, output[kTurnBytes] = {};
  std::vector<int64_t> late;
  SharedClient& client = shared->clients[0];
  for (int i = 0; i < times; ++i) {
    client.out_begin = shared->position.load();
    client.out_end = shared->position + kSharedBlock;  // in time once, so the next turn waits for it
    client.running = 1;
    share.Turn(input, nullptr, output, 0, 0, 48000);
    const int64_t deadline = now() + 2'000'000 + i % 10 * 50'000;
    share.Turn(input, nullptr, output, 0, 0, 48000, deadline);
    late.push_back(now() - deadline);
    Sleep(1);
  }
  client.running = 0;
  if (pro) AvRevertMmThreadCharacteristics(pro);
  UnmapViewOfFile(shared);
  CloseHandle(memory);
  std::sort(late.begin(), late.end());
  const double worst = static_cast<double>(late.back()) / 1e6;
  const bool ok = late.front() >= 0 && late[late.size() * 99 / 100] < 500'000;  // engine.cpp leaves 1 ms for this
  printf("%s  waiting in vain ends %.2f ms after the deadline, 1 in 100 %.2f, at worst %.2f\n", ok ? "ok  " : "FAIL", static_cast<double>(late[late.size() / 2]) / 1e6,
         static_cast<double>(late[late.size() * 99 / 100]) / 1e6, worst);
  return ok;
}
}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  timeBeginPeriod(1);
  SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
  bool ok = true;
  if (argc == 2 && !strcmp(argv[1], "deadline")) return Deadline(3000) ? 0 : 1;
  if (argc == 2) {  // `together`: only the programs together
    ok = Fresh() && Loud() && Together();
    return Agree() && ok ? 0 : 1;
  }
  if (argc == 3) {  // `pauses 0|1`: without and with waiting for the host
    for (const int frames : {64, 128, 256}) for (const int pause : {4, 6}) ok &= Case("as asked", frames, frames / 48.0 * .3, false, 0, false, pause, std::atoi(argv[2]) != 0);
    return ok ? 0 : 1;
  }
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
  for (const int frames : {64, 128, 256}) ok &= Case(("buffer " + std::to_string(frames) + ", pauses of 6 ms").c_str(), frames, frames / 48.0 * .3, false, 0, false, 6);
  for (const int frames : {64, 256}) ok &= Case(("buffer " + std::to_string(frames) + ", late start").c_str(), frames, 0, false, 0, false, 0, true, frames / 16);
  ok &= Deadline(1000);
  ok &= Fresh();
  ok &= Loud();
  ok &= Together();
  ok &= Agree();
  return ok ? 0 : 1;
}
