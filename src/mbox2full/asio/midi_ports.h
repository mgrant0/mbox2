// A MIDI input and output that Windows programs see as "Mbox 2 MIDI", made with Tobias Erichsen's virtualMIDI driver
// (it comes with his loopMIDI and rtpMIDI; teVirtualMIDI64.dll is loaded if it is there, and there is no MIDI if not).
// The engine moves the bytes between these ports and the Mbox 2.
//
// The ports belong to the driver's DLL rather than to a stream, so a DAW doesn't see them vanish when it changes the
// buffer size.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "asio/midi_side.h"

namespace mbox2::asio {

inline constexpr wchar_t kMidiPortName[] = L"Mbox 2 MIDI";

class MidiPorts final : public MidiSide {
 public:
  MidiPorts() = default;
  ~MidiPorts() { Close(); }
  MidiPorts(const MidiPorts&) = delete;
  MidiPorts& operator=(const MidiPorts&) = delete;

  // Both wait for Windows to list the ports, or stop listing them: 0.2 to 0.5 s, at most kListedMs. That way whoever
  // looks for MIDI ports after loading the driver finds them, and a port never meets the remains of the one before.
  bool Open(std::string* error);
  void Close();
  int listed_after_ms() const { return listed_after_ms_; }  // -1: not in time

  // Engine side; none of these wait for the MIDI driver, and all work before Open() too (nothing goes in or out).
  // While detached, what programs send is thrown away.
  void Attach(bool attached) override;
  // The next bytes for MIDI out, at most `size`.
  size_t TakeOutgoing(uint8_t* data, size_t size) override;
  // One whole message that arrived at MIDI in.
  void PutIncoming(const uint8_t* message, size_t size) override;
  uint64_t lost() const { return lost_; }

 private:
  static void CALLBACK OnData(void* port, uint8_t* data, DWORD size, DWORD_PTR self);
  void Deliver();

  HMODULE dll_ = nullptr;
  void* port_ = nullptr;
  int listed_after_ms_ = -1;
  std::mutex lock_;  // the queues
  bool attached_ = false, quit_ = false, open_ = false;
  std::deque<uint8_t> outgoing_;
  std::deque<std::vector<uint8_t>> incoming_;
  HANDLE wake_ = nullptr;
  std::thread thread_;  // hands incoming messages to the MIDI driver, which the audio thread mustn't wait for
  std::atomic<uint64_t> lost_{0};
};

}  // namespace mbox2::asio
