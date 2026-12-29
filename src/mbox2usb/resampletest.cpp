// Checks resample.h: sines through it in uneven pieces, as in the program, against the same sines made at the new rate.
#include <cstdio>
#include <cstdlib>

#include "../mbox2full/asio/settled.h"
#include "resample.h"

namespace {
constexpr double kPi = 3.14159265358979323846;

// The level of a sine of `hz` in the output and of everything else, in dB relative to the input's.
bool Case(int from, int to, double hz, double folded, double lowest_error, bool passes) {
  mbox2usb::Resampler r(from, to);
  const double amplitude = 0.5 * 8388607;
  std::vector<uint8_t> out;
  int64_t in_frames = 0;
  const auto feed = [&](int frames) {
    std::vector<uint8_t> in;
    for (int i = 0; i < frames; ++i, ++in_frames)
      for (const double sign : {1.0, -1.0}) {
        const long v = std::lround(sign * amplitude * std::sin(2 * kPi * hz * static_cast<double>(in_frames) / from));
        for (int b = 0; b < 3; ++b) in.push_back(static_cast<uint8_t>(v >> 8 * b));
      }
    r.Put(in.data(), frames);
  };
  while (out.size() < 6u * static_cast<size_t>(to)) {
    int count = 64;
    if (to == 44100) feed(r.Missing(count));
    else feed(64), count = r.Ready();
    const size_t at = out.size();
    out.resize(at + 6 * static_cast<size_t>(count));
    r.Take(out.data() + at, count);
  }
  const int64_t made = static_cast<int64_t>(out.size() / 6);
  bool ok = std::llabs(made * from - in_frames * to) <= static_cast<int64_t>(from) * 2;
  // Least squares for sine and cosine at the expected frequency, over whole seconds' worth of the settled part.
  const int skip = 400, n = to / 10 * 9;
  double worst_level = 0, worst_rest = -200;
  for (int channel = 0; channel < 2; ++channel) {
    double s = 0, c = 0, ss = 0, cc = 0, sc = 0, total = 0;
    std::vector<double> x(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
      const uint8_t* p = &out[6 * static_cast<size_t>(i + skip) + 3 * static_cast<size_t>(channel)];
      x[static_cast<size_t>(i)] = (static_cast<int32_t>(static_cast<uint32_t>(p[0]) << 8 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 24) >> 8) / amplitude;
      const double a = 2 * kPi * folded * i / to, sn = std::sin(a), cs = std::cos(a), v = x[static_cast<size_t>(i)];
      s += v * sn, c += v * cs, ss += sn * sn, cc += cs * cs, sc += sn * cs;
    }
    const double d = ss * cc - sc * sc;
    if (d <= 0) return false;
    const double a = (s * cc - c * sc) / d, b = (c * ss - s * sc) / d;
    for (int i = 0; i < n; ++i) {
      const double t = 2 * kPi * folded * i / to, e = x[static_cast<size_t>(i)] - a * std::sin(t) - b * std::cos(t);
      total += e * e;
    }
    worst_level = channel ? std::max(worst_level, std::hypot(a, b)) : std::hypot(a, b);
    worst_rest = std::max(worst_rest, 10 * std::log10(2 * total / n + 1e-20));
  }
  const double level = 20 * std::log10(worst_level + 1e-10);
  ok &= worst_rest < lowest_error && (passes ? std::abs(level) < 0.01 : level < lowest_error);
  std::printf("%s  %d -> %d, %5.0f Hz: level %8.3f dB, everything else %6.1f dB\n", ok ? "ok  " : "FAIL", from, to, hz, level, worst_rest);
  return ok;
}

// settled.h: packets at `before` Hz, then at `after`. Tells the new rate after `most` ms at the latest, and never the wrong one.
bool Settles(const char* name, double before, double after, int expected, int most) {
  mbox2::asio::SettledRate rate;
  double due = 0;
  int64_t sent = 0;
  int took = -1;
  bool wrong = false;
  for (int ms = 0; ms < 6050; ++ms) {
    due += (ms < 3050 ? before : after) / 1000;
    const int frames = static_cast<int>(static_cast<int64_t>(due) - sent);
    sent += frames;
    rate.Add(frames);
    if (ms < 3050) continue;
    if (took < 0 && rate.hz() == expected) took = ms - 3050;
    if (ms >= 3050 + most && rate.hz() != expected) wrong = true;
  }
  const bool ok = !wrong && took >= 0 && took <= most;
  std::printf("%s  %s: after %d ms\n", ok ? "ok  " : "FAIL", name, took);
  return ok;
}
}  // namespace

int main() {
  bool ok = true;
  ok &= Settles("S/PDIF from 48 to 44.1 kHz", 48000, 44100, 44100, 500) & Settles("from 44.1 to 48 kHz", 44100, 48000, 48000, 500);
  ok &= Settles("a clock 0.1% off", 48000, 44144, 44100, 500) & Settles("neither rate", 48000, 46000, 0, 200);
  for (const double hz : {100.0, 997.0, 10000.0, 19900.0}) ok &= Case(48000, 44100, hz, hz, -98, true) & Case(44100, 48000, hz, hz, -98, true);
  ok &= Case(48000, 44100, 23990, 44100 - 23990, -90, false);  // above 44.1 kHz's range: must be gone, not folded back
  return ok ? 0 : 1;
}
