// Windows picks a rate for each of its streams, but the Mbox 2 has one clock: streams at the other rate are converted.
// The real Mbox 2 behind the virtual device: the ASIO driver's engine (src/mbox2full/asio) with the virtual device's
// playback, recording and MIDI in the place of a DAW's.
#pragma once

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "asio/engine.h"
#include "device.h"
#include "resample.h"
#include "server.h"
#include "share.h"

namespace mbox2usb {

class Bridge final : public mbox2::asio::Engine::Client, public mbox2::asio::MidiSide {
 public:
  explicit Bridge(Server* server) : server_(server) {}
  ~Bridge() { Stop(); }
  void set_on_lost(std::function<void()> on_lost) { on_lost_ = std::move(on_lost); }  // running() became false; before Start()
  bool Start(std::string* error);  // the Mbox 2 must not be in use
  void Stop();
  bool ToMbox(const uint8_t* packets, size_t size);  // Server::OnOut
  bool running() const { return !lost_; }
  mbox2::asio::Engine::Stats stats() const { return engine_.stats(); }

 private:
  void WatchMode();
  void Send(Server::Input input, Converter* converter, const uint8_t* audio, int frames);
  int WindowsRate();
  int RecordMode();
  void CheckRate();
  void ChangeMode(int mode);
  void Process(const uint8_t* input, const uint8_t* spdif, uint8_t* output, int frames, int64_t position, int64_t time_ns) override;
  void DeviceLost() override;
  void Attach(bool attached) override;
  size_t TakeOutgoing(uint8_t* data, size_t size) override;
  void PutIncoming(const uint8_t* message, size_t size) override;

  Server* server_;
  Share share_;
  mbox2::asio::Engine engine_;
  std::atomic<bool> lost_{false}, quit_{false};
  std::function<void()> on_lost_;
  std::thread watcher_;
  // shared.h. What an ASIO driver asks for; without one, S/PDIF is on while the computer records from it, and the rate is
  // the computer's.
  int mode_ = mbox2::asio::kRate;
  int wrong_rate_ = 0;  // looks in a row at which the Mbox 2 ran at another rate than it was told, on its own clock
  int spdif_rate_ = 0;  // what the S/PDIF input last ran at, to start with that next time; 0: not known
  int windows_rate_ = mbox2::asio::kRate;  // what the computer's streams want, or the last one did
  Converter to_windows_[Server::kInputCount], from_windows_;  // for streams at another rate than the Mbox 2
  std::vector<uint8_t> converted_;
  std::mutex mutex_;
  std::deque<uint8_t> to_mbox_;  // MIDI bytes
  bool attached_ = false, computer_waits_ = false;
};

}  // namespace mbox2usb
