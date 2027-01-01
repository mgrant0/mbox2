// Duplex audio for a full-size Mbox 2 on Avid's firmware: analog inputs (interface 4) and main outputs (interface 2),
// 48 or 44.1 kHz, 24-bit big-endian, over VBoxUSB (src/mbox2probe/usb.h says why not WinUSB).
//
// The device's converters share one clock, which runs free of the PC's. Its input packets (one per 1 ms USB frame,
// 47 to 49 sample frames, or 44 to 45) carry that clock, so everything follows them: every input packet of n frames sends one output
// packet of n frames. Input waiting for a full ASIO buffer plus output waiting to be sent is then always exactly one
// buffer, so neither side can run dry or drift.
//
// The rest of the latency is the number of output packets in flight. VBoxUSB picks the USB frame numbers and doesn't
// tell them, so that number can come out 1 ms off at the start and higher after a stall. The engine measures it (Align)
// and adds or leaves out whole transfers until it is exactly queue_ms_, before Open() returns and after every stall.
//
// Each transfer carries several packets (HKCU\Software\Mbox2Usb TransferMs): engine.cpp says why.
//
// Clock: an input interface's alternate setting picks it, and the one selected last wins. On 3 the Mbox 2 runs on its
// own clock and its S/PDIF input (interface 5) is muted. On 2 it follows whatever is connected to S/PDIF in, and the
// input passes; with nothing connected it runs on its own clock too. There is no setting with both, so the user picks
// (Clock). S/PDIF out carries the main outputs whatever we do.
//
// The Mbox 2's MIDI ports (interface 6) are served by the same thread, for a MidiSide: only one program
// can have the device, so MIDI works while the audio does. Trouble with MIDI never stops the audio.
//
// The DAW computes on the engine's thread. Meanwhile the device plays from output already handed to Windows: as much
// as one buffer lasts, plus a safety margin (HKCU\Software\Mbox2Usb SafetyMs).
#pragma once

#include <windows.h>

#include <atomic>
#include <climits>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "asio/midi_side.h"
#include "asio/settled.h"
#include "asio/stream.h"
#include "mbox2probe/midi.h"
#include "mbox2probe/usb.h"

namespace mbox2::asio {

class Engine {
 public:
  using Client = StreamClient;
  using Stats = StreamStats;

  Engine() = default;
  ~Engine() { Close(); }
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Whether the Mbox 2 is there with the right driver; false with a message for the user otherwise.
  bool Find(std::string* error);
  // Starts the device and streams silence until Start(). Up to 5 s right after the device was plugged in.
  // The S/PDIF input is only open if the clock is kSpdif; hz should then be the rate of the device connected to it.
  bool Open(int frames, int hz, Clock clock, MidiSide* midi, Client* client, std::string* error);
  // Another rate or clock, with the device left open: only the audio stops, and streams silence again until Start(). MIDI goes on.
  // Opening the device again instead can leave its MIDI input dead until the next time, if notes arrive meanwhile. False: closed.
  bool Restart(int hz, Clock clock, std::string* error);
  void Start();
  // On return, Process() is not running and won't be called again until Start().
  void Stop();
  void Close();

  bool is_open() const { return thread_.joinable(); }
  bool lost() const { return lost_; }
  int rate() const { return hz_; }
  int input_latency(int frames) const;
  int output_latency(int frames) const;
  Stats stats() const;
  // During Process(): the latest moment (QueryPerformanceCounter time in ns) it can return without the device running dry.
  int64_t deadline() const { return deadline_ns_; }

 private:
  bool Stream(Clock clock, std::string* error);
  void Run();
  int QueueMs(int frames) const;
  bool Prime();
  int64_t* Done(uint8_t address);
  bool Stuck(int64_t now) const;
  bool Recover();
  bool SubmitOutput(const uint8_t* data, const int* frames);
  bool OnInput(probe::IsoTransfer* transfer);
  bool OnSpdif(probe::IsoTransfer* transfer);
  bool Take(probe::IsoTransfer* transfer, uint8_t* data, int* frames, bool* failed);
  bool Send(const int* frames);
  bool Align();
  void Block();
  void Drain(bool keep_midi);
  struct MidiPipe {
    uint8_t address;
    int in_flight = 0;
    int failures = 0;        // in a row
    bool broken = false;     // to be cleared once nothing is in flight
    int64_t retry_at = 0;    // QpcNanoseconds()
    std::vector<probe::IsoTransfer*> idle;
  };
  void ReadMidi(probe::IsoTransfer* transfer);
  void MidiFailed(MidiPipe* pipe, const std::string& error);
  void MendMidi(MidiPipe* pipe);
  void OnMidi(probe::IsoTransfer* transfer, bool ok);
  void WriteMidi();

  probe::Device device_;
  Client* client_ = nullptr;
  int frames_ = 0;
  int hz_ = kRate, nominal_ = kRate / 1000;  // the latter: whole frames per packet
  int per_transfer_ = 1;  // packets in each audio transfer
  int queue_ms_ = 0;  // output packets kept in flight
  bool spdif_ = false;  // interface 5 is streaming

  std::thread thread_;
  HANDLE ready_ = nullptr;
  std::atomic<bool> keep_midi_{false};  // when quitting
  std::atomic<bool> quit_{false}, lost_{false}, streaming_{false};
  CRITICAL_SECTION lock_;  // held around Process(); Start() and Stop() take it
  bool lock_ready_ = false;
  bool running_ = false;
  int64_t position_ = 0;

  // Engine thread only.
  std::vector<std::unique_ptr<probe::IsoTransfer>> transfers_;
  std::vector<probe::IsoTransfer*> free_outputs_;
  std::vector<std::unique_ptr<probe::IsoTransfer>> midi_transfers_;  // empty: none started
  std::vector<uint8_t> input_, output_, block_out_;  // little-endian; input_ + output_ hold frames_ in total
  // S/PDIF input waiting for a buffer. Its packets have the same sizes as the analog ones but may be a millisecond or
  // two behind, so it starts with a little silence and is delayed by that much.
  std::vector<uint8_t> spdif_fifo_, spdif_block_;
  MidiSide* midi_ = nullptr;  // null: no MIDI
  probe::MidiParser midi_parser_;
  // Only one transfer goes out at a time, so the device sets the pace.
  MidiPipe midi_in_pipe_{probe::kMidiInEndpoint}, midi_out_pipe_{probe::kMidiOutEndpoint};
  int midi_errors_ = 0;  // altogether
  uint64_t midi_in_bytes_ = 0, midi_out_bytes_ = 0;
  std::string failure_;
  int inputs_in_flight_ = 0, outputs_in_flight_ = 0;
  int failures_in_a_row_ = 0;
  int64_t done_ns_[3] = {};  // when a transfer last ended: input, output, S/PDIF input
  int recoveries_in_a_row_ = 0;
  // The fewest outputs in flight seen with no completion waiting, over the last window_ input packets. At such moments
  // the count is the true queue, or one more if an output's completion is just behind its input's; hence the fewest.
  int idle_fewest_ = INT_MAX, window_ = 0;
  int leave_out_ = 0;  // output packets still to leave out
  // When the current input transfer was due, judged by the earliest ones; and deadline(). Engine thread.
  int64_t due_ns_ = 0, deadline_ns_ = 0;
  int64_t last_submit_ns_ = 0;  // 0 until the first output packet after priming

  int frames_this_second_ = 0;  // engine thread
  SettledRate settled_;         // engine thread
  std::atomic<int> settled_rate_{0};
  std::atomic<int> measured_{0};
  std::atomic<uint64_t> packets_{0}, callbacks_{0}, dropped_{0}, added_{0}, gaps_{0}, late_{0}, failed_{0};
  std::atomic<double> max_process_us_{0};
};

}  // namespace mbox2::asio
