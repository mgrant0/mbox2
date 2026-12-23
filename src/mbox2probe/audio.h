// Sample formats, test tone, feedback and level measurements for mbox2probe. No USB or Windows code.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace probe {

constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 48000;
constexpr int kFrameBytes = 6;  // stereo, 24-bit packed

inline int32_t Sample24(const uint8_t* p, bool big_endian) {
  const uint32_t v = big_endian ? uint32_t{p[0]} << 16 | uint32_t{p[1]} << 8 | p[2]
                                : uint32_t{p[2]} << 16 | uint32_t{p[1]} << 8 | p[0];
  return static_cast<int32_t>(v ^ 0x800000u) - 0x800000;
}

// Writes a sample whose first and last bytes are equal, so it means the same in either byte order. The device's
// playback byte order isn't confirmed yet, and a normal sample read in the wrong order is full-scale noise however
// quiet the tone. The cost is 16-bit resolution.
inline void PutEitherOrder(double value, uint8_t* p) {
  value = std::max(-1.0, std::min(1.0, value));
  const uint16_t v = static_cast<uint16_t>(static_cast<int16_t>(std::lround(value * 32767.0)));
  p[0] = p[2] = static_cast<uint8_t>(v >> 8);
  p[1] = static_cast<uint8_t>(v);
}

// Byte-order test: read big-endian this is a 300 Hz tone, read little-endian 1200 Hz. Each tone lives in one outer
// byte (+-3 steps of 1/128, so -33 dBFS) and the middle byte is 0, so neither reading can be loud.
constexpr double kBigHz = 300, kLittleHz = 1200;
inline void WriteOrderTest(uint8_t* out, int frames, int64_t* position, int64_t length) {
  for (int i = 0; i < frames; ++i, ++*position, out += kFrameBytes) {
    const double t = *position < length ? 2 * kPi * static_cast<double>(*position) / kRate : 0;
    out[0] = out[3] = static_cast<uint8_t>(std::lround(3 * std::sin(kBigHz * t)));
    out[1] = out[4] = 0;
    out[2] = out[5] = static_cast<uint8_t>(std::lround(3 * std::sin(kLittleHz * t)));
  }
}

class Tone {
 public:
  Tone(double hz, double dbfs, bool left, bool right, int64_t frames)
      : step_(2 * kPi * hz / kRate), gain_(std::pow(10.0, dbfs / 20)), left_(left), right_(right), frames_(frames) {}

  void Write(uint8_t* out, int frames) {
    for (int i = 0; i < frames; ++i, ++position_, out += kFrameBytes) {
      double value = 0;
      if (position_ < frames_) {
        const double edge = static_cast<double>(std::min(position_, frames_ - 1 - position_)) / kFade;
        value = gain_ * std::min(1.0, edge) * std::sin(phase_);
        phase_ = std::fmod(phase_ + step_, 2 * kPi);
      }
      PutEitherOrder(left_ ? value : 0, out);
      PutEitherOrder(right_ ? value : 0, out + 3);
    }
  }

 private:
  static constexpr int kFade = kRate / 10;
  double step_, gain_, phase_ = 0;
  bool left_, right_;
  int64_t frames_, position_ = 0;
};

// Sample frames per 1 ms from a 3-byte feedback packet (USB 1.x: 10.14 fixed point), or 0 if it is more than 1% off
// 48 and 44.1: the first value or two after a start are wrong (49.5 seen).
inline double Feedback(const uint8_t* p, bool* big_endian) {
  const double little = (p[0] | p[1] << 8 | p[2] << 16) / 16384.0;
  const double big = (p[2] | p[1] << 8 | p[0] << 16) / 16384.0;
  const auto plausible = [](double v) { return (v > 47.52 && v < 48.48) || (v > 43.66 && v < 44.54); };
  *big_endian = false;
  if (plausible(little)) return little;
  if (plausible(big)) {
    *big_endian = true;
    return big;
  }
  return 0;
}

// Splits the measured rate into whole sample frames per packet.
class Pacer {
 public:
  void Set(double frames_per_ms) { rate_ = frames_per_ms; }
  double rate() const { return rate_; }
  int Next() {
    owed_ += rate_;
    const int frames = std::max(0, std::min(49, static_cast<int>(owed_)));  // 49 * 6 = 294 of 296 bytes
    owed_ -= frames;
    return frames;
  }

 private:
  double rate_ = kRate / 1000.0, owed_ = 0;
};

enum class Order { kSilent, kBig, kLittle, kUnclear };

// Audio changes little between samples in the right byte order and wildly in the wrong one.
inline Order GuessOrder(const std::vector<uint8_t>& raw) {
  double jump[2] = {};
  bool any = false;
  for (size_t i = kFrameBytes; i + kFrameBytes <= raw.size(); i += 3) {
    any = any || raw[i] || raw[i + 1] || raw[i + 2];
    for (int big = 0; big < 2; ++big) {
      jump[big] += std::abs(static_cast<double>(Sample24(&raw[i], big)) - Sample24(&raw[i - kFrameBytes], big));
    }
  }
  if (!any) return Order::kSilent;
  if (jump[1] * 2 < jump[0]) return Order::kBig;
  if (jump[0] * 2 < jump[1]) return Order::kLittle;
  return Order::kUnclear;
}

inline double Db(double value) { return value > 1e-9 ? 20 * std::log10(value) : -180.0; }

struct Levels {
  double peak = -180, rms = -180, tone = -180;  // dBFS; tone and peak: a full-scale sine is 0, its rms -3
};

inline Levels Measure(const std::vector<uint8_t>& raw, int channel, bool big_endian, double tone_hz) {
  const size_t frames = raw.size() / kFrameBytes;
  Levels levels;
  if (!frames) return levels;
  double mean = 0;
  for (size_t i = 0; i < frames; ++i) mean += Sample24(&raw[i * kFrameBytes + channel * 3], big_endian) / 8388608.0;
  mean /= static_cast<double>(frames);
  double peak = 0, square = 0;
  // The tone's level is the strongest of 0.1 s windows, so clock drift and a late start don't matter.
  constexpr size_t kWindow = kRate / 10;
  double re = 0, im = 0, best = 0;
  for (size_t i = 0; i < frames; ++i) {
    const double v = Sample24(&raw[i * kFrameBytes + channel * 3], big_endian) / 8388608.0 - mean;
    peak = std::max(peak, std::abs(v));
    square += v * v;
    const double phase = 2 * kPi * tone_hz * static_cast<double>(i % kWindow) / kRate;
    re += v * std::cos(phase);
    im += v * std::sin(phase);
    if (i % kWindow == kWindow - 1) {
      best = std::max(best, 2 * std::sqrt(re * re + im * im) / kWindow);
      re = im = 0;
    }
  }
  levels.peak = Db(peak);
  levels.rms = Db(std::sqrt(square / static_cast<double>(frames)));
  levels.tone = Db(best);
  return levels;
}

inline bool WriteWav(const std::string& path, const std::vector<uint8_t>& raw, bool big_endian) {
  std::vector<uint8_t> out(raw.begin(), raw.end() - static_cast<std::ptrdiff_t>(raw.size() % kFrameBytes));
  if (big_endian) {
    for (size_t i = 0; i + 3 <= out.size(); i += 3) std::swap(out[i], out[i + 2]);
  }
  const uint32_t bytes = static_cast<uint32_t>(out.size());
  std::vector<uint8_t> header;
  auto text = [&](const char* s) { header.insert(header.end(), s, s + 4); };
  auto number = [&](uint32_t v, int size) {
    for (int i = 0; i < size; ++i) header.push_back(static_cast<uint8_t>(v >> (8 * i)));
  };
  text("RIFF"), number(36 + bytes, 4), text("WAVE");
  text("fmt "), number(16, 4), number(1, 2), number(2, 2), number(kRate, 4), number(kRate * kFrameBytes, 4);
  number(kFrameBytes, 2), number(24, 2);
  text("data"), number(bytes, 4);
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file) return false;
  bool ok = std::fwrite(header.data(), 1, header.size(), file) == header.size();
  ok = std::fwrite(out.data(), 1, out.size(), file) == out.size() && ok;
  return std::fclose(file) == 0 && ok;
}

}  // namespace probe
