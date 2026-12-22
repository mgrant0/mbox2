// Where the engine takes MIDI from and gives it to: Windows ports (midi_ports.h) or the virtual USB device
// (src/mbox2usb). Called on the audio thread, so nothing here may wait for long.
#pragma once

#include <cstddef>
#include <cstdint>

namespace mbox2::asio {

class MidiSide {
 public:
  // While detached there is no Mbox 2, and what programs send is thrown away.
  virtual void Attach(bool attached) = 0;
  // The next bytes for MIDI out, at most `size`.
  virtual size_t TakeOutgoing(uint8_t* data, size_t size) = 0;
  // One whole message that arrived at MIDI in.
  virtual void PutIncoming(const uint8_t* message, size_t size) = 0;

 protected:
  ~MidiSide() = default;
};

}  // namespace mbox2::asio
