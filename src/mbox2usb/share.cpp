#include "share.h"

#include <algorithm>
#include <cstring>

namespace mbox2usb {
namespace {
using namespace mbox2::asio;

int32_t Sample(const uint8_t* p) { return static_cast<int32_t>(static_cast<uint32_t>(p[0]) << 8 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 24) >> 8; }

void Add(int32_t* to, const uint8_t* from, size_t bytes) {
  for (size_t i = 0; i < bytes; i += 3) *to++ += Sample(from + i);
}

HANDLE CreateTick(int client) {
  wchar_t name[64];
  swprintf_s(name, kSharedTick, client);
  return CreateEventW(nullptr, FALSE, FALSE, name);
}
int64_t QpcNanoseconds() {
  LARGE_INTEGER count, f;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&count);
  return count.QuadPart / f.QuadPart * 1'000'000'000 + count.QuadPart % f.QuadPart * 1'000'000'000 / f.QuadPart;
}
}  // namespace

Share::~Share() {
  Stop();
  if (shared_) UnmapViewOfFile(shared_);
  if (memory_) CloseHandle(memory_);
  for (const HANDLE tick : ticks_) {
    if (tick) CloseHandle(tick);
  }
  if (request_) CloseHandle(request_);
  if (timer_) CloseHandle(timer_);
}

bool Share::Start(int input_latency, int output_latency, int mode) {
  if (!shared_) {
    if (!memory_) memory_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), kSharedMemory);
    bool ticks = true;
    for (int i = 0; i < kSharedClients; ++i) {
      if (!ticks_[i]) ticks_[i] = CreateTick(i);
      ticks &= ticks_[i] != nullptr;
    }
    if (!timer_) timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!request_) request_ = CreateEventW(nullptr, FALSE, FALSE, kSharedRequest);
    if (memory_ && ticks && request_) shared_ = static_cast<Shared*>(MapViewOfFile(memory_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Shared)));
    if (!shared_) return false;
  }
  // A driver may still hold the memory from before: only `position` going on from there keeps its old output in the past.
  shared_->input_latency = input_latency;
  shared_->output_latency = output_latency;
  shared_->mode = mode;
  shared_->measured = 0;
  shared_->device_late = shared_->device_gaps = 0;  // the engine counts from 0 again; before `alive`, as drivers start from these
  std::fill(std::begin(had_output_), std::end(had_output_), false);
  ++shared_->session;
  shared_->alive = 1;
  shared_->switching = 0;
  return true;
}

void Share::Stop() {
  if (!shared_) return;
  shared_->alive = 0;
  shared_->switching = 0;
  for (const HANDLE tick : ticks_) SetEvent(tick);
}

void Share::Switching() {
  if (!shared_) return;
  shared_->switching = 1;
  shared_->alive = 0;
  for (const HANDLE tick : ticks_) SetEvent(tick);
}

int Share::Wanted(DWORD ms) {
  if (!shared_) {
    Sleep(ms);
    return 0;
  }
  WaitForSingleObject(request_, ms);
  int latest = 0;
  uint32_t since = 0;
  for (int i = 0; i < kSharedClients; ++i) {
    const int wanted = shared_->clients[i].wanted;
    if (ModeRate(wanted) != 44100 && ModeRate(wanted) != 48000) continue;
    wchar_t name[64];
    swprintf_s(name, kSharedClaim, i);
    const HANDLE claim = OpenMutexW(SYNCHRONIZE, FALSE, name);  // gone if the music program crashed
    if (!claim) continue;
    CloseHandle(claim);
    if (latest && static_cast<int32_t>(shared_->clients[i].since - since) < 0) continue;
    latest = wanted;
    since = shared_->clients[i].since;
  }
  return latest;
}

void Share::Wake() {
  if (request_) SetEvent(request_);
}

// Only for programs that kept up so far, so one that hangs costs this wait once.
void Share::WaitForOutput(int64_t end, int64_t deadline) {
  const auto missing = [&] {
    for (int i = 0; i < kSharedClients; ++i) {
      const SharedClient& client = shared_->clients[i];
      if (had_output_[i] && client.running && client.out_end < end) return true;
    }
    return false;
  };
  for (int64_t now; missing() && (now = QpcNanoseconds()) < deadline;) {
    if (deadline - now < 800'000) {  // sleeping now would often end after the deadline
      SwitchToThread();
      continue;
    }
    LARGE_INTEGER due;
    due.QuadPart = -1000;  // 0.1 ms; Windows makes it up to 0.5
    if (timer_ && SetWaitableTimerEx(timer_, &due, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(timer_, 2);
    else SwitchToThread();
  }
}

void Share::Turn(const uint8_t* input, const uint8_t* spdif, uint8_t* output, uint64_t late, uint64_t gaps, int measured, int64_t deadline) {
  if (!shared_) return;
  const int64_t position = shared_->position;
  WaitForOutput(position + kSharedBlock, deadline);
  SharedPieces(shared_->input, position, kSharedBlock, [&](uint8_t* ring, size_t at, size_t bytes) { memcpy(ring, input + at, bytes); });
  if (spdif) SharedPieces(shared_->spdif, position, kSharedBlock, [&](uint8_t* ring, size_t at, size_t bytes) { memcpy(ring, spdif + at, bytes); });
  int32_t sum[kSharedBlock * 2];  // limited only at the end, when everything is in
  bool mixed = false;
  for (int i = 0; i < kSharedClients; ++i) {
    SharedClient& client = shared_->clients[i];
    const int64_t end = std::min<int64_t>(client.out_end, position + kSharedBlock);
    const int64_t begin = std::max<int64_t>(client.out_begin, position);
    if (begin < end) {
      if (!mixed) std::fill(std::begin(sum), std::end(sum), 0), Add(sum, output, kSharedBlock * kSharedFrameBytes);
      mixed = true;
      int32_t* const to = sum + (begin - position) * 2;
      SharedPieces(client.output, begin, end - begin, [&](uint8_t* ring, size_t at, size_t bytes) { Add(to + at / 3, ring, bytes); });
    }
    const bool full = end == position + kSharedBlock && begin < end;
    if (had_output_[i] && !full && client.running) ++client.dry;
    had_output_[i] = full;
  }
  for (int i = 0; mixed && i < kSharedBlock * 2; ++i) {
    const int32_t sample = std::clamp(sum[i], -0x800000, 0x7fffff);
    for (int b = 0; b < 3; ++b) output[i * 3 + b] = static_cast<uint8_t>(sample >> 8 * b);
  }
  shared_->measured = static_cast<uint64_t>(measured);
  shared_->device_late = late;
  shared_->device_gaps = gaps;
  shared_->position = position + kSharedBlock;
  for (int i = 0; i < kSharedClients; ++i) {
    if (shared_->clients[i].running) SetEvent(ticks_[i]);
  }
}

}  // namespace mbox2usb
