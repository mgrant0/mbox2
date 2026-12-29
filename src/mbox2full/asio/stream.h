// What the engine (engine.h) and the ASIO driver's connection to it (link.h) have in common. The driver is also built for 32-bit
// programs, the engine and its USB code aren't.
#pragma once

#include <cstdint>

namespace mbox2::asio {

inline constexpr int kRate = 48000;  // unless asked for the other one
inline constexpr int kOtherRate = 44100;
inline constexpr int kChannels = 2;  // per interface
inline constexpr int kInputs = 4;    // analog 1 and 2, S/PDIF left and right
inline constexpr int kSampleBytes = 3;  // 24-bit little-endian towards the DAW, big-endian on the wire
inline constexpr int kFrameBytes = kChannels * kSampleBytes;
inline constexpr int kMinFrames = 64;
inline constexpr int kMaxFrames = 2048;
inline constexpr int kGranularity = 32;
inline constexpr int kDefaultFrames = 256;
constexpr bool BufferAllowed(long frames) {
  return frames >= kMinFrames && frames <= kMaxFrames && frames % kGranularity == 0;
}

enum class Clock { kInternal = 0, kSpdif = 1 };  // also the ASIO clock source indexes

class StreamClient {
 public:
  // One buffer on the audio thread: `frames` interleaved stereo 24-bit little-endian frames each way. `spdif` is null
  // if the S/PDIF input isn't open.
  // `position` counts frames since Start(); `time_ns` is QueryPerformanceCounter time.
  virtual void Process(const uint8_t* input, const uint8_t* spdif, uint8_t* output, int frames, int64_t position, int64_t time_ns) = 0;
  // The device stopped (unplugged, PC suspended); nothing streams until Close() and Open().
  virtual void DeviceLost() = 0;

 protected:
  ~StreamClient() = default;
};

// The fields the test host prints; those marked - don't exist in this engine and stay 0.
struct StreamStats {
  uint64_t periods = 0;          // 1 ms input packets since Open()
  uint64_t callbacks = 0;        // Process() calls since Start()
  uint64_t input_underruns = 0;  // -
  uint64_t input_waits = 0;      // -
  uint64_t input_dropped = 0;    // output packets left out to get back to the reported latency, after a stall
  uint64_t input_realigns = 0;   // silent output packets added to get back to it
  uint64_t capture_gaps = 0;     // input packets lost
  uint64_t late_periods = 0;     // times the output ran dry, or output transfers that failed, whichever is more
  uint64_t latency_changes = 0;  // -
  double max_process_us = 0;
  int measured_rate = 0;  // Hz, over the last second; 0 before that
  int settled_rate = 0;   // 44100 or 48000 once it has run at that for 0.4 s, else 0
  int input_safety = 0;  // output safety margin, frames
  int input_age_frames = 0;
  int output_queue_frames = 0;
  uint64_t arrivals[4] = {};  // -
  double slack_min_us = 0, slack_mean_us = 0, slack_max_us = 0;  // -
};

}  // namespace mbox2::asio
