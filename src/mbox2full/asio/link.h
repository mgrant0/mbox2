// The ASIO driver's connection to the program that has the Mbox 2 (shared.h). Takes the place of an Engine in the driver.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "asio/shared.h"
#include "asio/stream.h"

namespace mbox2::asio {

constexpr bool LinkFramesAllowed(long frames) { return frames >= kSharedBlock && frames <= kMaxFrames && frames % kSharedBlock == 0; }

class Link {
 public:
  Link() = default;
  ~Link() { Close(); }
  Link(const Link&) = delete;
  Link& operator=(const Link&) = delete;

  bool Find(std::string* error);  // whether the program runs and has the Mbox 2
  int OtherRate();  // the rate other music programs use the Mbox 2 at, which then can't change; 0: none
  // Has the program change the Mbox 2's rate and clock if needed, which takes about half a second.
  bool Open(int frames, int hz, bool spdif, StreamClient* client, std::string* error);
  void Start();
  void Stop();  // on return, Process() is not running and won't be called again until Start()
  void Close();

  bool is_open() const { return thread_.joinable(); }
  bool lost() const { return lost_; }
  int input_latency(int frames) const;
  int output_latency(int frames) const;
  StreamStats stats() const;

 private:
  bool Attach();
  bool Map(std::string* error);
  bool Claim(int mode, std::string* error);
  void Unmap();
  void Run();
  void Turn();
  int Ahead(int frames) const;
  void LogDropouts();

  Shared* shared_ = nullptr;
  SharedClient* mine_ = nullptr;  // null: not connected
  HANDLE memory_ = nullptr, tick_ = nullptr, request_ = nullptr, claim_ = nullptr;
  StreamClient* client_ = nullptr;
  int frames_ = 0;
  bool spdif_ = false;
  uint32_t session_ = 0;
  std::thread thread_;
  std::atomic<bool> quit_{false}, lost_{false};
  CRITICAL_SECTION lock_;  // held around Process(); Start() and Stop() take it
  bool lock_ready_ = false;
  bool running_ = false;
  int64_t next_ = 0, start_ = 0;  // the next input frame to hand over, and the first one
  std::vector<uint8_t> in_, in_spdif_, out_;

  std::atomic<uint64_t> callbacks_{0}, skipped_{0};
  std::atomic<double> max_process_us_{0};
  // When the output came too late, for the log: the time, how long the host's longest turn before it took, and by how many frames
  // this thread was behind when it woke up.
  struct Dropout {
    SYSTEMTIME time;
    int turn_us, behind;
  };
  static constexpr size_t kDropouts = 200;
  std::vector<Dropout> dropouts_;  // room for kDropouts, so the audio thread never allocates
  uint64_t dry_seen_ = 0;
  double turn_us_ = 0;
  int64_t behind_ = 0;
  uint64_t dry_ = 0, device_late_ = 0, device_gaps_ = 0;  // as they were at Start()
};

}  // namespace mbox2::asio
