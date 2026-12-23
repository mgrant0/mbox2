#include "bridge.h"

#include <algorithm>
#include <vector>

#include "asio/log.h"
#include "usbmidi.h"

namespace mbox2usb {
namespace {
constexpr int kFrames = mbox2::asio::kMinFrames;  // per turn; the computer's transfers are the real buffer
constexpr size_t kRoom = 96;  // MIDI bytes waiting (about 30 ms at MIDI's speed) before the computer has to wait
static_assert(kFrameBytes == mbox2::asio::kFrameBytes);
static_assert(kFrames == mbox2::asio::kSharedBlock && kFrameBytes == mbox2::asio::kSharedFrameBytes);
}  // namespace

bool Bridge::Start(std::string* error) {
  if (!engine_.Open(kFrames, false, this, this, error)) return false;
  if (!share_.Start(engine_.input_latency(kFrames), engine_.output_latency(kFrames))) mbox2::asio::Log("no memory to share with the ASIO driver");
  engine_.Start();
  return true;
}

void Bridge::Stop() {
  share_.Stop();
  engine_.Stop();
  engine_.Close();
}

void Bridge::Process(const uint8_t* input, const uint8_t*, uint8_t* output, int frames, int64_t, int64_t) {
  server_->Push(input, frames);
  server_->Pull(output, frames);
  const auto s = engine_.stats();
  share_.Turn(input, output, s.late_periods, s.capture_gaps);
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
