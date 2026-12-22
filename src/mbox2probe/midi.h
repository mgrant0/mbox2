// MIDI on the Mbox 2's interface 6 (vendor class, "Midiman" format as Linux calls it in sound/usb/midi.c): groups of
// four bytes, up to three MIDI bytes and then port << 4 | count. No USB or Windows code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace probe {

constexpr uint8_t kMidiInterface = 6;
constexpr uint8_t kMidiInEndpoint = 0x81, kMidiOutEndpoint = 0x02;  // interrupt, bulk; 0x82 refuses reads (Linux ignores it too)
constexpr int kMidiPacket = 16;  // four groups

// Appends one message, or part of a stream, as groups.
inline void PackMidi(const uint8_t* data, size_t size, std::vector<uint8_t>* groups) {
  for (size_t i = 0; i < size; i += 3) {
    const size_t count = size - i < 3 ? size - i : 3;
    for (size_t k = 0; k < 3; ++k) groups->push_back(k < count ? data[i + k] : uint8_t{0});
    groups->push_back(static_cast<uint8_t>(count));
  }
}

// Appends the MIDI bytes in a packet; empty groups are skipped.
inline void UnpackMidi(const uint8_t* packet, size_t size, std::vector<uint8_t>* data) {
  for (size_t i = 0; i + 4 <= size; i += 4) data->insert(data->end(), packet + i, packet + i + (packet[i + 3] & 3));
}

// Splits a MIDI byte stream into whole messages: running status is written out, real-time bytes inside another message
// come out on their own, and system exclusive comes out whole.
class MidiParser {
 public:
  template <typename Emit>
  void Feed(uint8_t byte, Emit&& emit) {
    if (byte >= 0xF8) {
      emit(&byte, size_t{1});
      return;
    }
    if (sysex_) {
      if (byte == 0xF7) {
        message_.push_back(byte);
        emit(message_.data(), message_.size());
        Reset();
        return;
      }
      if (byte < 0x80) {
        if (message_.size() < kMaxSysex) {
          message_.push_back(byte);
        } else {
          Reset();
        }
        return;
      }
      Reset();  // cut short by another message
    }
    if (byte >= 0x80) {
      message_.assign(1, byte);
      need_ = Length(byte);
      sysex_ = byte == 0xF0;
      if (sysex_) return;
      if (!need_) message_.clear();
    } else {
      if (message_.empty()) return;  // data without a status
      message_.push_back(byte);
    }
    if (need_ && message_.size() == need_) {
      emit(message_.data(), message_.size());
      if (message_[0] < 0xF0) {
        message_.resize(1);  // running status
      } else {
        Reset();
      }
    }
  }

 private:
  static constexpr size_t kMaxSysex = 65536;
  static size_t Length(uint8_t status) {
    if (status < 0xF0) return (status & 0xE0) == 0xC0 ? 2 : 3;
    if (status == 0xF2) return 3;
    if (status == 0xF1 || status == 0xF3) return 2;
    return status == 0xF6 ? 1 : 0;
  }
  void Reset() {
    message_.clear();
    need_ = 0;
    sysex_ = false;
  }
  std::vector<uint8_t> message_;
  size_t need_ = 0;
  bool sysex_ = false;
};

}  // namespace probe
