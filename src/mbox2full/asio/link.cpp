#include "asio/link.h"

#include <avrt.h>

#include <algorithm>
#include <cstring>

#include "asio/log.h"
#include "asio/names.h"

namespace mbox2::asio {
namespace {

constexpr DWORD kWait = 100;
constexpr ULONGLONG kLostAfter = 1000;  // ms without a turn

int64_t QpcNanoseconds() {
  LARGE_INTEGER count, f;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&count);
  return count.QuadPart / f.QuadPart * 1'000'000'000 + count.QuadPart % f.QuadPart * 1'000'000'000 / f.QuadPart;
}

}  // namespace

// How far the output is put ahead of the earliest possible place, which would leave the host 1 ms to compute. This gives it about
// as long as a buffer lasts. HKCU\Software\Mbox2Usb AheadFrames overrides it.
int Link::Ahead(int frames) const {
  DWORD value = 0, size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AheadFrames", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
    return static_cast<int>(std::min<DWORD>(value, 4096));
  return std::max(frames - kSharedBlock, kSharedBlock);
}

bool Link::Map(std::string* error) {
  if (!shared_) {
    memory_ = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kSharedMemory);
    tick_ = OpenEventW(SYNCHRONIZE, FALSE, kSharedTick);
    if (memory_ && tick_) shared_ = static_cast<Shared*>(MapViewOfFile(memory_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Shared)));
  }
  if (shared_ && shared_->alive) return true;
  Unmap();
  *error = "The Mbox 2 isn't connected. Plug it in, wait until Windows shows it as a sound device, and try again.";
  return false;
}

void Link::Unmap() {
  if (shared_) UnmapViewOfFile(shared_);
  for (HANDLE* handle : {&memory_, &tick_}) {
    if (*handle) CloseHandle(*handle);
    *handle = nullptr;
  }
  shared_ = nullptr;
}

bool Link::Find(std::string* error) { return Map(error); }

bool Link::Open(int frames, Engine::Client* client, std::string* error) {
  Close();
  if (!Map(error)) return false;
  claim_ = CreateMutexW(nullptr, FALSE, kSharedClient);
  if (!claim_ || GetLastError() == ERROR_ALREADY_EXISTS) {
    if (claim_) CloseHandle(claim_);
    claim_ = nullptr;
    *error = "Another program is using the Mbox 2's ASIO driver. Close it there first.";
    return false;
  }
  frames_ = frames;
  client_ = client;
  session_ = shared_->session;
  in_.assign(static_cast<size_t>(frames) * kSharedFrameBytes, 0);
  out_.assign(static_cast<size_t>(frames) * kSharedFrameBytes, 0);
  quit_ = lost_ = false;
  running_ = false;
  InitializeCriticalSection(&lock_);
  lock_ready_ = true;
  thread_ = std::thread([this] { Run(); });
  return true;
}

void Link::Start() {
  EnterCriticalSection(&lock_);
  next_ = start_ = shared_->position;
  callbacks_ = skipped_ = 0;
  max_process_us_ = 0;
  dry_ = shared_->dry;
  device_late_ = shared_->device_late;
  device_gaps_ = shared_->device_gaps;
  const int64_t first = next_ + frames_ + Ahead(frames_);
  shared_->out_begin = first;
  shared_->out_end = first;
  shared_->running = 1;
  running_ = true;
  LeaveCriticalSection(&lock_);
}

void Link::Stop() {
  if (!is_open()) return;
  EnterCriticalSection(&lock_);
  if (running_) {
    shared_->running = 0;
    shared_->out_begin = shared_->out_end.load();  // silent at once
  }
  running_ = false;
  LeaveCriticalSection(&lock_);
}

void Link::Close() {
  if (thread_.joinable()) {
    Stop();
    quit_ = true;
    thread_.join();
  }
  if (lock_ready_) DeleteCriticalSection(&lock_);
  lock_ready_ = false;
  if (claim_) CloseHandle(claim_);
  claim_ = nullptr;
  Unmap();
}

// A sample going in and out again in the same turn takes the program's input + output latency. Here it goes out frames + Ahead()
// later.
int Link::input_latency(int frames) const { return frames + (shared_ ? shared_->input_latency - kSharedBlock : 0); }
int Link::output_latency(int frames) const { return kSharedBlock + Ahead(frames) + (shared_ ? shared_->output_latency.load() : 0); }

Engine::Stats Link::stats() const {
  Engine::Stats s;
  s.callbacks = callbacks_;
  s.input_dropped = skipped_;
  s.max_process_us = max_process_us_;
  s.input_safety = Ahead(frames_);
  s.input_age_frames = frames_;
  if (shared_) {
    s.periods = static_cast<uint64_t>(shared_->position - start_) / kSharedBlock;
    s.late_periods = shared_->dry - dry_ + shared_->device_late - device_late_;
    s.capture_gaps = shared_->device_gaps - device_gaps_;
  }
  return s;
}

void Link::Run() {
  DWORD task = 0;
  HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  if (mmcss) AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_CRITICAL);
  int64_t seen = shared_->position;
  ULONGLONG seen_at = GetTickCount64();
  while (!quit_) {
    WaitForSingleObject(tick_, kWait);
    const int64_t position = shared_->position;
    const ULONGLONG now = GetTickCount64();
    if (position != seen) seen = position, seen_at = now;
    if (!shared_->alive || shared_->session != session_ || now - seen_at > kLostAfter) {
      lost_ = true;
      break;
    }
    EnterCriticalSection(&lock_);
    while (running_ && !quit_ && shared_->position - next_ >= frames_) Turn();
    LeaveCriticalSection(&lock_);
  }
  if (lost_) {
    Log("ASIO: the Mbox 2 is gone");
    client_->DeviceLost();
  }
  if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
}

void Link::Turn() {
  // So late that this buffer's output could no longer be heard: leave out whole buffers, which keeps the delay the same.
  const int64_t ahead = shared_->out_end - next_ - frames_;  // Ahead() as it was at Start()
  const int64_t behind = shared_->position - next_ - frames_;
  int64_t skip = 0;
  if (behind >= ahead + frames_) {
    skip = behind / frames_ * frames_;
    next_ += skip;
    skipped_ += static_cast<uint64_t>(skip / frames_);
  }
  SharedPieces(shared_->input, next_, frames_, [&](uint8_t* ring, size_t at, size_t bytes) { memcpy(in_.data() + at, ring, bytes); });
  const int64_t begin = QpcNanoseconds();
  client_->Process(in_.data(), nullptr, out_.data(), frames_, next_ - start_, begin);
  max_process_us_ = std::max(max_process_us_.load(), static_cast<double>(QpcNanoseconds() - begin) / 1000);
  ++callbacks_;
  const int64_t to = next_ + frames_ + ahead;
  SharedPieces(shared_->output, to, frames_, [&](uint8_t* ring, size_t at, size_t bytes) { memcpy(ring, out_.data() + at, bytes); });
  if (skip) shared_->out_begin = to;
  shared_->out_end = to + frames_;
  next_ += frames_;
}

}  // namespace mbox2::asio
