// Windows' side always runs at 48 kHz. While a music program has the Mbox 2 at 44.1 kHz through ASIO, Windows' audio is converted.
// The real Mbox 2 behind the virtual device: the ASIO driver's engine (src/mbox2full/asio) with the virtual device's
// playback, recording and MIDI in the place of a DAW's.
#pragma once

#include <atomic>
#include <deque>
#include <mutex>
#include <optional>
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
  bool Start(std::string* error);  // the Mbox 2 must not be in use
  void Stop();
  bool ToMbox(const uint8_t* packets, size_t size);  // Server::OnOut
  bool running() const { return !lost_; }
  mbox2::asio::Engine::Stats stats() const { return engine_.stats(); }

 private:
  void WatchMode();
  int RecordMode();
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
  std::thread watcher_;
  // shared.h. What an ASIO driver asks for; without one, S/PDIF is on while the computer records from it, and 48 kHz otherwise.
  int mode_ = mbox2::asio::kRate;
  int other_rate_ = 0;  // looks in a row at which the device on S/PDIF ran at the other rate
  std::optional<Resampler> to_windows_, spdif_to_windows_, from_windows_;  // only at 44.1 kHz
  std::vector<uint8_t> converted_, converted_spdif_;
  std::mutex mutex_;
  std::deque<uint8_t> to_mbox_;  // MIDI bytes
  bool attached_ = false, computer_waits_ = false;
};

}  // namespace mbox2usb
