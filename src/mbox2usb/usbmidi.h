// USB MIDI 1.0 event packets (the class format: cable << 4 | code index, then up to three MIDI bytes). One cable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mbox2usb {

// Appends one whole MIDI message (as MidiParser emits it) as event packets.
inline void PackEvents(const uint8_t* m, size_t size, std::vector<uint8_t>* out) {
  auto put = [&](uint8_t code, const uint8_t* data, size_t count) {
    out->push_back(code);
    for (size_t i = 0; i < 3; ++i) out->push_back(i < count ? data[i] : uint8_t{0});
  };
  if (!size) return;
  if (m[0] == 0xF0) {
    for (size_t at = 0; at < size; at += 3) {
      const size_t left = size - at;
      if (left > 3) put(0x4, m + at, 3);                              // goes on
      else put(static_cast<uint8_t>(0x4 + left), m + at, left);       // ends with 1, 2 or 3 bytes
    }
  } else if (m[0] >= 0xF8) {
    put(0xF, m, 1);
  } else if (m[0] >= 0xF0) {
    put(size == 1 ? 0x5 : size == 2 ? 0x2 : 0x3, m, size);
  } else if (m[0] >= 0x80) {
    put(static_cast<uint8_t>(m[0] >> 4), m, size);
  }
}

// Appends the MIDI bytes in a transfer of event packets. Codes 0 and 1 are reserved and skipped.
inline void UnpackEvents(const uint8_t* packets, size_t size, std::vector<uint8_t>* out) {
  static constexpr uint8_t kBytes[16] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
  for (size_t i = 0; i + 4 <= size; i += 4) out->insert(out->end(), packets + i + 1, packets + i + 1 + kBytes[packets[i] & 0xF]);
}

}  // namespace mbox2usb
