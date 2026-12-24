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
constexpr ULONGLONG kSwitchTime = 6000;  // ms to wait for another rate

int64_t QpcNanoseconds() {
  LARGE_INTEGER count, f;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&count);
  return count.QuadPart / f.QuadPart * 1'000'000'000 + count.QuadPart % f.QuadPart * 1'000'000'000 / f.QuadPart;
}

// Whether a driver is connected at this number.
bool Claimed(int client) {
  wchar_t name[64];
  swprintf_s(name, kSharedClaim, client);
  const HANDLE claim = OpenMutexW(SYNCHRONIZE, FALSE, name);
  if (claim) CloseHandle(claim);
  return claim != nullptr;
}

}  // namespace

// How far the output is put ahead of the earliest possible place, which would leave the host 1 ms to compute. This gives it a
// buffer's length and at least 0.6 ms more; with a block less, a busy host was late now and then. HKCU\Software\Mbox2Usb AheadFrames overrides it.
int Link::Ahead(int frames) const {
  DWORD value = 0, size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"AheadFrames", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
    return static_cast<int>(std::min<DWORD>(value, 4096));
  return frames;
}

bool Link::Attach() {
  if (shared_) return true;
  memory_ = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kSharedMemory);
  request_ = OpenEventW(EVENT_MODIFY_STATE, FALSE, kSharedRequest);
  if (memory_ && request_) shared_ = static_cast<Shared*>(MapViewOfFile(memory_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Shared)));
  if (!shared_) Unmap();
  return shared_ != nullptr;
}

bool Link::Map(std::string* error) {
  Attach();
  for (const ULONGLONG start = GetTickCount64(); shared_ && shared_->switching && GetTickCount64() - start < kSwitchTime;) Sleep(10);
  if (shared_ && shared_->alive) return true;
  Unmap();
  *error = "The Mbox 2 isn't connected. Plug it in, wait until Windows shows it as a sound device, and try again.";
  return false;
}

void Link::Unmap() {
  if (shared_) UnmapViewOfFile(shared_);
  for (HANDLE* handle : {&memory_, &tick_, &request_}) {
    if (*handle) CloseHandle(*handle);
    *handle = nullptr;
  }
  shared_ = nullptr;
}

bool Link::Find(std::string* error) { return Map(error); }

int Link::OtherRate() {
  if (!Attach()) return 0;
  for (int i = 0; i < kSharedClients; ++i) {
    const SharedClient& client = shared_->clients[i];
    if (&client != mine_ && client.wanted && Claimed(i)) return ModeRate(client.wanted);
  }
  return 0;
}

// Takes a free SharedClient, unless others use another rate. One driver at a time.
bool Link::Claim(int mode, std::string* error) {
  const HANDLE lock = CreateMutexW(nullptr, FALSE, kSharedLock);
  // WAIT_ABANDONED: the program that had it crashed, and it is ours now.
  if (const DWORD got = lock ? WaitForSingleObject(lock, 2000) : WAIT_FAILED; got != WAIT_OBJECT_0 && got != WAIT_ABANDONED) {
    if (lock) CloseHandle(lock);
    *error = "Another music program is just connecting to the Mbox 2. Try again.";
    return false;
  }
  const int other = OtherRate();
  if (other && other != ModeRate(mode)) {
    *error = std::string("Another music program uses the Mbox 2 at ") + (other == kRate ? "48" : "44.1") + " kHz. Choose the same sample rate here, or close it there.";
  } else {
    *error = "Too many programs are using the Mbox 2's ASIO driver. Close one of them first.";
    for (int i = 0; i < kSharedClients && !claim_; ++i) {
      wchar_t name[64];
      swprintf_s(name, kSharedClaim, i);
      claim_ = CreateMutexW(nullptr, FALSE, name);
      if (claim_ && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(claim_);
        claim_ = nullptr;
      }
      if (!claim_) continue;
      swprintf_s(name, kSharedTick, i);
      tick_ = OpenEventW(SYNCHRONIZE, FALSE, name);
      mine_ = &shared_->clients[i];
      mine_->running = 0;  // a program that crashed may have left it on
      mine_->out_begin = mine_->out_end.load();
      mine_->since = ++shared_->requests;
      mine_->wanted = mode;
    }
  }
  ReleaseMutex(lock);
  CloseHandle(lock);
  return mine_ && tick_;
}

bool Link::Open(int frames, int hz, bool spdif, StreamClient* client, std::string* error) {
  Close();
  if (!Map(error)) return false;
  const int mode = SharedMode(hz, spdif);
  if (!Claim(mode, error)) {
    Close();
    return false;
  }
  SetEvent(request_);
  for (const ULONGLONG start = GetTickCount64(); shared_->mode != mode || !shared_->alive; Sleep(5)) {
    if (GetTickCount64() - start < kSwitchTime) continue;
    Close();
    *error = "The Mbox 2 didn't change its sample rate. Unplug it, plug it in again and try once more.";
    return false;
  }
  frames_ = frames;
  spdif_ = spdif;
  client_ = client;
  session_ = shared_->session;
  in_.assign(static_cast<size_t>(frames) * kSharedFrameBytes, 0);
  in_spdif_.assign(static_cast<size_t>(frames) * kSharedFrameBytes, 0);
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
  dry_ = dry_seen_ = mine_->dry;
  dropouts_.clear();
  dropouts_.reserve(kDropouts);
  turn_us_ = 0;
  behind_ = 0;
  device_late_ = shared_->device_late;
  device_gaps_ = shared_->device_gaps;
  const int64_t first = next_ + frames_ + Ahead(frames_);
  mine_->out_begin = first;
  mine_->out_end = first;
  mine_->running = 1;
  running_ = true;
  LeaveCriticalSection(&lock_);
}

void Link::Stop() {
  if (!is_open()) return;
  bool stopped = false;
  EnterCriticalSection(&lock_);
  if (running_) {
    stopped = true;
    mine_->running = 0;
    mine_->out_begin = mine_->out_end.load();  // silent at once
  }
  running_ = false;
  LeaveCriticalSection(&lock_);
  if (stopped) LogDropouts();
}

// One line per second that had any.
void Link::LogDropouts() {
  for (size_t i = 0; i < dropouts_.size();) {
    const Dropout first = dropouts_[i];
    int count = 0, turn = 0, behind = 0;
    for (; i < dropouts_.size() && dropouts_[i].time.wSecond == first.time.wSecond && dropouts_[i].time.wMinute == first.time.wMinute; ++i) {
      ++count;
      turn = std::max(turn, dropouts_[i].turn_us);
      behind = std::max(behind, dropouts_[i].behind);
    }
    Log("ASIO output too late at %02d:%02d:%02d: %d times; longest turn %.1f ms, up to %d frames behind", first.time.wHour, first.time.wMinute, first.time.wSecond, count,
        turn / 1000.0, behind);
  }
  if (dropouts_.size() == kDropouts) Log("ASIO output too late: only the first %zu are listed", kDropouts);
}

void Link::Close() {
  if (thread_.joinable()) {
    Stop();
    quit_ = true;
    thread_.join();
  }
  if (lock_ready_) DeleteCriticalSection(&lock_);
  lock_ready_ = false;
  if (mine_) mine_->wanted = 0;
  mine_ = nullptr;
  if (claim_) CloseHandle(claim_);
  claim_ = nullptr;
  Unmap();
}

// A sample going in and out again in the same turn takes the program's input + output latency. Here it goes out frames + Ahead()
// later.
int Link::input_latency(int frames) const { return frames + (shared_ ? shared_->input_latency - kSharedBlock : 0); }
int Link::output_latency(int frames) const { return kSharedBlock + Ahead(frames) + (shared_ ? shared_->output_latency.load() : 0); }

StreamStats Link::stats() const {
  StreamStats s;
  s.callbacks = callbacks_;
  s.input_dropped = skipped_;
  s.max_process_us = max_process_us_;
  s.input_safety = Ahead(frames_);
  s.input_age_frames = frames_;
  if (mine_) {
    s.periods = static_cast<uint64_t>(shared_->position - start_) / kSharedBlock;
    s.late_periods = mine_->dry - dry_ + shared_->device_late - device_late_;
    s.measured_rate = static_cast<int>(shared_->measured);
    s.input_waits = mine_->dry - dry_;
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
    // The host may never close this; it mustn't hold others up, or count as late.
    EnterCriticalSection(&lock_);
    mine_->running = 0;
    mine_->out_begin = mine_->out_end.load();
    mine_->wanted = 0;
    LeaveCriticalSection(&lock_);
    Log(shared_->alive || shared_->switching ? "ASIO: the Mbox 2's settings changed" : "ASIO: the Mbox 2 is gone");
    client_->DeviceLost();
  }
  if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
}

void Link::Turn() {
  // So late that this buffer's output could no longer be heard: leave out whole buffers, which keeps the delay the same.
  const int64_t ahead = mine_->out_end - next_ - frames_;  // Ahead() as it was at Start()
  const int64_t behind = shared_->position - next_ - frames_;
  behind_ = std::max(behind_, behind);
  int64_t skip = 0;
  if (behind >= ahead + frames_) {
    skip = behind / frames_ * frames_;
    next_ += skip;
    // Before the first buffer nothing is lost: this thread only woke up late, so the stream starts here.
    if (!callbacks_) start_ = next_;
    else skipped_ += static_cast<uint64_t>(skip / frames_);
  }
  SharedPieces(shared_->input, next_, frames_, [&](uint8_t* ring, size_t at, size_t bytes) { memcpy(in_.data() + at, ring, bytes); });
  if (spdif_) SharedPieces(shared_->spdif, next_, frames_, [&](uint8_t* ring, size_t at, size_t bytes) { memcpy(in_spdif_.data() + at, ring, bytes); });
  const int64_t begin = QpcNanoseconds();
  client_->Process(in_.data(), spdif_ ? in_spdif_.data() : nullptr, out_.data(), frames_, next_ - start_, begin);
  const double took = static_cast<double>(QpcNanoseconds() - begin) / 1000;
  max_process_us_ = std::max(max_process_us_.load(), took);
  turn_us_ = std::max(turn_us_, took);
  ++callbacks_;
  const int64_t to = next_ + frames_ + ahead;
  SharedPieces(mine_->output, to, frames_, [&](uint8_t* ring, size_t at, size_t bytes) { memcpy(ring, out_.data() + at, bytes); });
  if (skip) mine_->out_begin = to;
  mine_->out_end = to + frames_;
  next_ += frames_;
  if (const uint64_t dry = mine_->dry; dry != dry_seen_) {
    if (dropouts_.size() < kDropouts) {
      Dropout d{{}, static_cast<int>(turn_us_), static_cast<int>(behind_)};
      GetLocalTime(&d.time);
      dropouts_.push_back(d);
    }
    dry_seen_ = dry;
  }
  if (behind < frames_) turn_us_ = took, behind_ = 0;  // caught up
}

}  // namespace mbox2::asio
