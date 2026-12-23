// Converts stereo 24-bit little-endian audio between 44.1 and 48 kHz, for Windows' streams while the Mbox 2 runs at the other rate. Both rates come from the Mbox 2's one clock, so the ratio is exactly 160:147 and nothing drifts. Flat to 20 kHz; what
// would fold back below 20 kHz is about 100 dB down. Delay: half of kTaps input frames.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mbox2usb {

class Resampler {
 public:
  static constexpr int kTaps = 80;

  Resampler(int from_hz, int to_hz) : up_(to_hz / 300), down_(from_hz / 300), table_(static_cast<size_t>(up_) * kTaps), history_(2 * (kTaps - 1), 0.0) {
    constexpr double kPi = 3.14159265358979323846, kBeta = 10.06;  // Kaiser window, 100 dB
    const double cut = 22050.0 / from_hz;  // the middle of the slope, in cycles per input frame
    for (int phase = 0; phase < up_; ++phase) {
      double sum = 0;
      double* row = &table_[static_cast<size_t>(phase) * kTaps];
      for (int i = 0; i < kTaps; ++i) {
        const double t = i - (kTaps / 2 - 1) - static_cast<double>(phase) / up_, w = t / (kTaps / 2);
        const double x = 2 * kPi * cut * t;
        row[i] = std::abs(w) < 1 ? (t == 0 ? 1 : std::sin(x) / x) * Bessel(kBeta * std::sqrt(1 - w * w)) : 0;
        sum += row[i];
      }
      for (int i = 0; i < kTaps; ++i) row[i] /= sum;
    }
  }

  void Reset() {
    history_.assign(2 * (kTaps - 1), 0.0);
    phase_ = 0;
  }
  // Input frames still missing before Take(frames) can run.
  int Missing(int frames) const { return std::max(0, (phase_ + (frames - 1) * down_) / up_ + kTaps - Held()); }
  int Ready() const {
    const int spare = Held() - kTaps;
    return spare < 0 ? 0 : (spare * up_ + up_ - 1 - phase_) / down_ + 1;
  }
  void Put(const uint8_t* in, int frames) {
    for (int i = 0; i < 2 * frames; ++i, in += 3)
      history_.push_back(static_cast<int32_t>(static_cast<uint32_t>(in[0]) << 8 | static_cast<uint32_t>(in[1]) << 16 | static_cast<uint32_t>(in[2]) << 24) >> 8);
  }
  void Take(uint8_t* out, int frames) {
    size_t base = 0;
    for (int n = 0; n < frames; ++n) {
      const double* row = &table_[static_cast<size_t>(phase_) * kTaps];
      const double* in = &history_[2 * base];
      double left = 0, right = 0;
      for (int i = 0; i < kTaps; ++i) left += row[i] * in[2 * i], right += row[i] * in[2 * i + 1];
      for (const double value : {left, right}) {
        const long v = std::lround(std::clamp(value, -8388608.0, 8388607.0));
        for (int b = 0; b < 3; ++b) *out++ = static_cast<uint8_t>(v >> 8 * b);
      }
      phase_ += down_;
      base += static_cast<size_t>(phase_ / up_);
      phase_ %= up_;
    }
    history_.erase(history_.begin(), history_.begin() + static_cast<std::ptrdiff_t>(2 * base));
  }

 private:
  int Held() const { return static_cast<int>(history_.size() / 2); }
  static double Bessel(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 60; ++k) term *= (x / (2 * k)) * (x / (2 * k)), sum += term;
    return sum;
  }

  int up_, down_, phase_ = 0;
  std::vector<double> table_, history_;
};

// One stream's converter, whatever the rates.
class Converter {
 public:
  // From now on. False: they are the same, so there is nothing to convert.
  bool Set(int from_hz, int to_hz) {
    Resampler* const wanted = from_hz == to_hz ? nullptr : from_hz > to_hz ? &down_ : &up_;
    if (wanted && wanted != now_) wanted->Reset();
    now_ = wanted;
    return now_ != nullptr;
  }
  Resampler* operator->() { return now_; }

 private:
  Resampler up_{44100, 48000}, down_{48000, 44100};
  Resampler* now_ = nullptr;
};

}  // namespace mbox2usb
