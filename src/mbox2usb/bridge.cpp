#include "bridge.h"

#include <timeapi.h>

#include <algorithm>
#include <cstdlib>
#include <vector>

#include "asio/log.h"
#include "asio/names.h"
#include "usbmidi.h"

namespace mbox2usb {
namespace {
constexpr int kFrames = mbox2::asio::kMinFrames;  // per turn; the computer's transfers are the real buffer
constexpr DWORD kRateLook = 250;
constexpr ULONGLONG kRateBack = 2000;  // ms; music programs often close the driver just to open it again
constexpr int kWrongRateLooks = 8;     // before reporting it
constexpr size_t kRoom = 96;  // MIDI bytes waiting (about 30 ms at MIDI's speed) before the computer has to wait
static_assert(kFrameBytes == mbox2::asio::kFrameBytes);
static_assert(kFrames == mbox2::asio::kSharedBlock && kFrameBytes == mbox2::asio::kSharedFrameBytes);
constexpr DWORD kFillAtOnce = 4;  // ms
constexpr DWORD kHold = 1000;  // ms a stream that just starts is kept waiting for the Mbox 2 to change its rate
constexpr wchar_t kWindowsRate[] = L"WindowsRate";  // in the settings: the last one, so the first sound needs no change

int SavedWindowsRate() {
  DWORD value = 0, size = sizeof value;
  RegGetValueW(HKEY_CURRENT_USER, mbox2::asio::kSettingsKey, kWindowsRate, RRF_RT_REG_DWORD, nullptr, &value, &size);
  return value == mbox2::asio::kOtherRate ? mbox2::asio::kOtherRate : mbox2::asio::kRate;
}
}  // namespace

bool Bridge::Start(std::string* error) {
  mode_ = windows_rate_ = SavedWindowsRate();
  if (!engine_.Open(kFrames, mode_, mbox2::asio::Clock::kInternal, this, this, error)) return false;
  if (!share_.Start(engine_.input_latency(kFrames), engine_.output_latency(kFrames), mode_)) mbox2::asio::Log("no memory to share with the ASIO driver");
  engine_.Start();
  quit_ = false;
  server_->set_on_rate([this] { share_.Wake(); });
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
  Send(Server::kLine, &to_windows_[Server::kLine], input, frames);
  Send(Server::kSpdif, &to_windows_[Server::kSpdif], spdif, frames);
  if (from_windows_.Set(server_->play_rate(), mbox2::asio::ModeRate(mode_))) {
    const int count = from_windows_->Missing(frames);
    converted_.resize(static_cast<size_t>(count) * kFrameBytes);
    server_->Pull(converted_.data(), count);
    from_windows_->Put(converted_.data(), count);
    from_windows_->Take(output, frames);
  } else {
    server_->Pull(output, frames);
  }
  const auto s = engine_.stats();
  share_.Turn(input, spdif, output, s.late_periods, s.capture_gaps, s.measured_rate, engine_.deadline());
}

void Bridge::Send(Server::Input input, Converter* converter, const uint8_t* audio, int frames) {
  if (!converter->Set(mbox2::asio::ModeRate(mode_), server_->record_rate(input))) {
    server_->Push(input, audio, frames);
    return;
  }
  if (audio) {
    (*converter)->Put(audio, frames);
  } else {
    converted_.assign(static_cast<size_t>(frames) * kFrameBytes, 0);
    (*converter)->Put(converted_.data(), frames);
  }
  const int count = (*converter)->Ready();
  converted_.resize(static_cast<size_t>(count) * kFrameBytes);
  (*converter)->Take(converted_.data(), count);
  server_->Push(input, converted_.data(), count);
}

void Bridge::WatchMode() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);  // Windows' audio is silent while it changes the rate
  ULONGLONG asio_seen = 0, record_seen = 0;  // 0: long ago
  while (!quit_) {
    const int wanted = share_.Wanted(kRateLook);
    const ULONGLONG now = GetTickCount64();
    if (wanted) asio_seen = now;
    if (server_->record_stats(Server::kSpdif).recording) record_seen = now;
    if (quit_ || lost_) continue;
    CheckRate();
    const auto recently = [now](ULONGLONG seen) { return seen && now - seen <= kRateBack; };
    int mode = wanted;
    if (!mode && recently(asio_seen)) continue;
    if (!mode) mode = recently(record_seen) ? RecordMode() : WindowsRate();
    if (mode != mode_) ChangeMode(mode);
  }
}

// The Mbox 2 only changes if none of the computer's streams wants the rate it has. Playback counts more than recording.
int Bridge::WindowsRate() {
  const Server::Open open = server_->open();
  const int now = mbox2::asio::ModeRate(mode_), before = windows_rate_;
  if (open.play == now || open.line == now) windows_rate_ = now;
  else if (open.play || open.line) windows_rate_ = open.play ? open.play : open.line;
  if (windows_rate_ != before) {
    const DWORD value = static_cast<DWORD>(windows_rate_);
    RegSetKeyValueW(HKEY_CURRENT_USER, mbox2::asio::kSettingsKey, kWindowsRate, REG_DWORD, &value, sizeof value);
  }
  return windows_rate_;
}

// It can refuse a rate, which would play everything at the wrong pitch. Logged once per change.
void Bridge::CheckRate() {
  const int hz = mbox2::asio::ModeRate(mode_), measured = engine_.stats().measured_rate;
  if (mbox2::asio::ModeSpdif(mode_) || !measured || std::abs(measured - hz) < hz / 100) {
    wrong_rate_ = 0;
  } else if (++wrong_rate_ == kWrongRateLooks) {
    mbox2::asio::Log("WARNING: the Mbox 2 runs at %d Hz instead of %d Hz. Unplug it and plug it in again.", measured, hz);
  }
}

// S/PDIF on. The device connected there sets the rate; Windows' audio is only converted if we know about it.
int Bridge::RecordMode() {
  using namespace mbox2::asio;
  if (!ModeSpdif(mode_)) return SharedMode(spdif_rate_ ? spdif_rate_ : ModeRate(mode_), true);
  if (const int settled = engine_.stats().settled_rate) spdif_rate_ = settled;
  return spdif_rate_ ? SharedMode(spdif_rate_, true) : mode_;
}

void Bridge::ChangeMode(int mode) {
  const int hz = mbox2::asio::ModeRate(mode);
  const bool spdif = mbox2::asio::ModeSpdif(mode);
  mbox2::asio::Log("changing to %d Hz%s", hz, spdif ? ", S/PDIF input on" : "");
  share_.Switching();
  engine_.Stop();
  // Windows' streams go on meanwhile, in silence, so its drivers notice nothing. Playback that is just starting waits instead, so
  // nothing of it is lost.
  std::atomic<bool> done{false};
  const bool hold = !server_->play_stats().playing;
  std::thread filler([&] {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    timeBeginPeriod(1);
    const DWORD start = timeGetTime();
    // If it comes late all the same, the silence lasts longer: catching up at once would take more than Windows has ready.
    for (DWORD last = start; !done; Sleep(1)) {
      const DWORD now = timeGetTime();
      for (DWORD n = std::min(now - last, kFillAtOnce); n; --n) server_->Idle(!hold || now - start > kHold);
      last = now;
    }
    timeEndPeriod(1);
  });
  mode_ = mode;
  std::string error;
  const bool ok = engine_.Restart(hz, spdif ? mbox2::asio::Clock::kSpdif : mbox2::asio::Clock::kInternal, &error);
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
  if (on_lost_) on_lost_();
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
