#include "bridge.h"

#include <timeapi.h>

#include <algorithm>
#include <vector>

#include "asio/log.h"
#include "usbmidi.h"

namespace mbox2usb {
namespace {
constexpr int kFrames = mbox2::asio::kMinFrames;  // per turn; the computer's transfers are the real buffer
constexpr DWORD kRateLook = 250;
constexpr ULONGLONG kRateBack = 2000;  // ms; music programs often close the driver just to open it again
constexpr size_t kRoom = 96;  // MIDI bytes waiting (about 30 ms at MIDI's speed) before the computer has to wait
static_assert(kFrameBytes == mbox2::asio::kFrameBytes);
static_assert(kFrames == mbox2::asio::kSharedBlock && kFrameBytes == mbox2::asio::kSharedFrameBytes);
}  // namespace

bool Bridge::Start(std::string* error) {
  if (!engine_.Open(kFrames, mbox2::asio::kRate, mbox2::asio::Clock::kInternal, this, this, error)) return false;
  if (!share_.Start(engine_.input_latency(kFrames), engine_.output_latency(kFrames), mode_)) mbox2::asio::Log("no memory to share with the ASIO driver");
  engine_.Start();
  quit_ = false;
  watcher_ = std::thread([this] { WatchMode(); });
  return true;
}

void Bridge::Stop() {
  quit_ = true;
  if (watcher_.joinable()) watcher_.join();
  share_.Stop();
  engine_.Stop();
  engine_.Close();
}

void Bridge::Process(const uint8_t* input, const uint8_t* spdif, uint8_t* output, int frames, int64_t, int64_t) {
  if (to_windows_) {
    to_windows_->Put(input, frames);
    int count = to_windows_->Ready();
    converted_.resize(static_cast<size_t>(count) * kFrameBytes);
    to_windows_->Take(converted_.data(), count);
    server_->Push(converted_.data(), count);
    count = from_windows_->Missing(frames);
    converted_.resize(static_cast<size_t>(count) * kFrameBytes);
    server_->Pull(converted_.data(), count);
    from_windows_->Put(converted_.data(), count);
    from_windows_->Take(output, frames);
  } else {
    server_->Push(input, frames);
    server_->Pull(output, frames);
  }
  const auto s = engine_.stats();
  share_.Turn(input, spdif, output, s.late_periods, s.capture_gaps, s.measured_rate);
}

void Bridge::WatchMode() {
  ULONGLONG idle_since = GetTickCount64();
  while (!quit_) {
    const int wanted = share_.Wanted(kRateLook);
    const ULONGLONG now = GetTickCount64();
    if (wanted) idle_since = now;
    if (quit_ || lost_) continue;
    if (wanted && wanted != mode_) ChangeMode(wanted);
    else if (!wanted && mode_ != mbox2::asio::kRate && now - idle_since > kRateBack) ChangeMode(mbox2::asio::kRate);
  }
}

void Bridge::ChangeMode(int mode) {
  const int hz = mbox2::asio::ModeRate(mode);
  const bool spdif = mbox2::asio::ModeSpdif(mode);
  mbox2::asio::Log("changing to %d Hz%s", hz, spdif ? ", S/PDIF input on" : "");
  share_.Switching();
  engine_.Stop();
  // Windows' streams go on meanwhile, in silence, so its drivers notice nothing.
  std::atomic<bool> done{false};
  std::thread filler([&] {
    std::vector<uint8_t> block(static_cast<size_t>(kFramesPerMs) * kFrameBytes);
    const DWORD start = timeGetTime();
    for (DWORD n = 0; !done; Sleep(1)) {
      for (; n < timeGetTime() - start; ++n) {
        std::fill(block.begin(), block.end(), uint8_t{0});
        server_->Push(block.data(), kFramesPerMs);
        server_->Pull(block.data(), kFramesPerMs);
      }
    }
  });
  engine_.Close();
  if (hz == mbox2::asio::kRate) {
    to_windows_.reset();
    from_windows_.reset();
  } else {
    to_windows_.emplace(hz, mbox2::asio::kRate);
    from_windows_.emplace(mbox2::asio::kRate, hz);
  }
  mode_ = mode;
  std::string error;
  const bool ok = engine_.Open(kFrames, hz, spdif ? mbox2::asio::Clock::kSpdif : mbox2::asio::Clock::kInternal, this, this, &error);
  done = true;
  filler.join();
  if (!ok || lost_) {
    mbox2::asio::Log("the change failed: %s", error.c_str());
    DeviceLost();  // everything starts over
    return;
  }
  share_.Start(engine_.input_latency(kFrames), engine_.output_latency(kFrames), mode);
  engine_.Start();
}

void Bridge::DeviceLost() {
  lost_ = true;
  share_.Stop();
}

void Bridge::Attach(bool attached) {
  bool release = false;
  {
    std::lock_guard lock(mutex_);
    attached_ = attached;
    to_mbox_.clear();
    std::swap(release, computer_waits_);
  }
  if (release) server_->ReleaseOut();
}

bool Bridge::ToMbox(const uint8_t* packets, size_t size) {
  std::vector<uint8_t> bytes;
  UnpackEvents(packets, size, &bytes);
  std::lock_guard lock(mutex_);
  if (!attached_) return true;
  to_mbox_.insert(to_mbox_.end(), bytes.begin(), bytes.end());
  computer_waits_ = to_mbox_.size() > kRoom;
  return !computer_waits_;
}

size_t Bridge::TakeOutgoing(uint8_t* data, size_t size) {
  bool release = false;
  size_t count = 0;
  {
    std::lock_guard lock(mutex_);
    count = std::min(size, to_mbox_.size());
    std::copy_n(to_mbox_.begin(), count, data);
    to_mbox_.erase(to_mbox_.begin(), to_mbox_.begin() + static_cast<std::ptrdiff_t>(count));
    if (computer_waits_ && to_mbox_.size() <= kRoom / 2) std::swap(release, computer_waits_);
  }
  if (release) server_->ReleaseOut();
  return count;
}

void Bridge::PutIncoming(const uint8_t* message, size_t size) {
  std::vector<uint8_t> events;
  PackEvents(message, size, &events);
  server_->Send(events.data(), events.size());
}

}  // namespace mbox2usb
