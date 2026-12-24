// Lets music programs' ASIO drivers (src/mbox2full/asio/link.h) use the Mbox 2 along with Windows: hands them the input, and mixes
// their output in.
#pragma once

#include <windows.h>

#include <cstdint>

#include "asio/shared.h"

namespace mbox2usb {

class Share {
 public:
  ~Share();
  bool Start(int input_latency, int output_latency, int mode);  // false: no ASIO, everything else works
  void Stop();
  void Switching();  // like Stop(), but Start() follows soon with another mode
  // The mode (shared.h) the driver that connected last needs; 0 without one. The others follow. Waits for a change, at most `ms`.
  int Wanted(DWORD ms);
  void Wake();  // ends that wait
  // One turn of kSharedBlock frames; `spdif` may be null, `output` already holds Windows' audio. `late` and `gaps` are the Mbox 2's own
  // troubles, `measured` its real rate. After a hold-up many turns come at once, faster than a music program can answer: this waits for
  // it until `deadline` (QueryPerformanceCounter time in ns), the latest moment that costs no sound.
  void Turn(const uint8_t* input, const uint8_t* spdif, uint8_t* output, uint64_t late, uint64_t gaps, int measured, int64_t deadline = 0);

 private:
  void WaitForOutput(int64_t end, int64_t deadline);
  mbox2::asio::Shared* shared_ = nullptr;
  HANDLE memory_ = nullptr, ticks_[mbox2::asio::kSharedClients] = {}, request_ = nullptr;
  HANDLE timer_ = nullptr;
  bool had_output_[mbox2::asio::kSharedClients] = {};
};

}  // namespace mbox2usb
