// Lets one ASIO driver (src/mbox2full/asio/link.h) use the Mbox 2 along with Windows: hands it the input, and mixes its output in.
#pragma once

#include <windows.h>

#include <cstdint>

#include "asio/shared.h"

namespace mbox2usb {

class Share {
 public:
  ~Share();
  bool Start(int input_latency, int output_latency, int rate);  // false: no ASIO, everything else works
  void Stop();
  void Switching();  // like Stop(), but Start() follows soon with another rate
  // The rate the connected driver needs; 0 without one. Waits for a change, at most `ms`.
  int Wanted(DWORD ms);
  // One turn of kSharedBlock frames; `output` already holds Windows' audio. `late` and `gaps` are the Mbox 2's own troubles.
  void Turn(const uint8_t* input, uint8_t* output, uint64_t late, uint64_t gaps);

 private:
  mbox2::asio::Shared* shared_ = nullptr;
  HANDLE memory_ = nullptr, tick_ = nullptr, request_ = nullptr;
  bool had_output_ = false;
};

}  // namespace mbox2usb
