// Which of the two rates the Mbox 2 has been running at for the last 0.4 s, judged by the size of its 1 ms packets. Much sooner than
// counting a whole second, for following the clock of a device on S/PDIF.
#pragma once

#include <cstdlib>
#include <initializer_list>

namespace mbox2::asio {

class SettledRate {
 public:
  void Add(int frames) {
    sum_ += frames;
    if (++packets_ < kWindow) return;
    const int hz = sum_ * (1000 / kWindow);
    int near_hz = 0;
    for (const int rate : {44100, 48000}) {
      if (std::abs(hz - rate) <= rate / 200) near_hz = rate;
    }
    same_ = !near_hz ? 0 : near_hz == last_ ? same_ + 1 : 1;
    last_ = near_hz;
    sum_ = packets_ = 0;
  }
  int hz() const { return same_ >= kWindows ? last_ : 0; }  // 0: neither, or not for long enough

 private:
  static constexpr int kWindow = 100, kWindows = 4;
  int sum_ = 0, packets_ = 0, last_ = 0, same_ = 0;
};

}  // namespace mbox2::asio
