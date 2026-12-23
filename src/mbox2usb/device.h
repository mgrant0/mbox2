// What the virtual device looks like to the computer: a standard USB Audio Class 1 device with playback, recording and MIDI, so
// Windows, Linux and macOS use the drivers they come with.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mbox2usb {

// 1209:0003 is one of pid.codes' IDs for private testing. A release needs an ID of its own (free there for open source).
// Not Avid's 0DBA:3000: systems have workarounds for the real device under that ID.
constexpr uint16_t kVendor = 0x1209, kProduct = 0x0003, kRelease = 0x0001;
constexpr uint8_t kPlayInterface = 1, kRecordInterface = 2, kMidiInterface = 3, kSpdifInterface = 4;
constexpr uint8_t kInEndpoint = 0x81, kOutEndpoint = 0x01;  // MIDI, bulk
constexpr uint8_t kPlayEndpoint = 0x02, kRecordEndpoint = 0x83, kSpdifEndpoint = 0x84;  // isochronous
constexpr uint16_t PacketBytes(bool high_speed) { return high_speed ? 512 : 64; }  // MIDI
constexpr int kFrameBytes = 6;                              // stereo, 24-bit little-endian
constexpr int kRates[] = {44100, 48000};                    // each stream has its own
constexpr int kDefaultRate = 48000;
constexpr uint16_t kAudioPacket = 49 * kFrameBytes;         // up to 1 ms and a frame

// How many frames each ms has: always 48, or 44 and every tenth time 45.
class Milliseconds {
 public:
  int Next(int rate) {
    rest_ += rate;
    const int frames = rest_ / 1000;
    rest_ %= 1000;
    return frames;
  }

 private:
  int rest_ = 0;
};
constexpr uint8_t kInterfaceClasses[5][3] = {{1, 1, 0}, {1, 2, 0}, {1, 2, 0}, {1, 3, 0}, {1, 2, 0}};  // audio control, two streaming, MIDI, streaming

inline const std::vector<uint8_t>& DeviceDescriptor() {
  static const std::vector<uint8_t> d = {18, 1, 0x10, 0x01, 0, 0, 0, 64, kVendor & 0xFF, kVendor >> 8, kProduct & 0xFF,
                                         kProduct >> 8, kRelease & 0xFF, kRelease >> 8, 1, 2, 0, 1};
  return d;
}

// High speed is a fallback: some virtual host controllers count every interval in 1/8 ms, as high speed does.
inline std::vector<uint8_t> ConfigurationDescriptor(bool high_speed) {
  const uint8_t interval = high_speed ? 4 : 1;  // 1 ms
  const uint8_t bulk_low = PacketBytes(high_speed) & 0xFF, bulk_high = static_cast<uint8_t>(PacketBytes(high_speed) >> 8);
  std::vector<uint8_t> c = {
      9, 2, 0, 0, 5, 1, 0, 0x80, 50,          // five interfaces, 100 mA
      9, 4, 0, 0, 0, 1, 1, 0, 0,              // interface 0: audio control
      12, 0x24, 1, 0x00, 0x01, 75, 0, 4, kPlayInterface, kRecordInterface, kMidiInterface, kSpdifInterface,
      12, 0x24, 2, 1, 0x01, 0x01, 0, 2, 3, 0, 0, 0,   //   terminal 1: stereo from the computer
      9, 0x24, 3, 2, 0x01, 0x03, 0, 1, 0,             //   terminal 2: speaker, fed by 1
      12, 0x24, 2, 3, 0x03, 0x06, 0, 2, 3, 0, 0, 0,   //   terminal 3: stereo line input
      9, 0x24, 3, 4, 0x01, 0x01, 0, 3, 0,             //   terminal 4: to the computer, fed by 3
      12, 0x24, 2, 5, 0x05, 0x06, 0, 2, 3, 0, 0, 0,   //   terminal 5: stereo S/PDIF input
      9, 0x24, 3, 6, 0x01, 0x01, 0, 5, 0,             //   terminal 6: to the computer, fed by 5
      9, 4, kPlayInterface, 0, 0, 1, 2, 0, 0,         // interface 1: playback, stopped
      9, 4, kPlayInterface, 1, 1, 1, 2, 0, 0,         //   and running
      7, 0x24, 1, 1, 1, 0x01, 0x00,                   //   PCM into terminal 1
      14, 0x24, 2, 1, 2, 3, 24, 2, 0x44, 0xAC, 0x00, 0x80, 0xBB, 0x00,  // stereo, 24-bit, 44100 or 48000 Hz
      // Adaptive: the computer sends 1 ms per packet and the Mbox 2's clock decides how fast packets go.
      9, 5, kPlayEndpoint, 0x09, kAudioPacket & 0xFF, kAudioPacket >> 8, interval, 0, 0,
      7, 0x25, 1, 1, 0, 0, 0,                         //   the rate can be set
      9, 4, kRecordInterface, 0, 0, 1, 2, 0, 0,       // interface 2: recording, stopped
      9, 4, kRecordInterface, 1, 1, 1, 2, 0, 0,       //   and running
      7, 0x24, 1, 4, 1, 0x01, 0x00,                   //   PCM from terminal 4
      14, 0x24, 2, 1, 2, 3, 24, 2, 0x44, 0xAC, 0x00, 0x80, 0xBB, 0x00,  // stereo, 24-bit, 44100 or 48000 Hz
      // Asynchronous: the Mbox 2's clock.
      9, 5, kRecordEndpoint, 0x05, kAudioPacket & 0xFF, kAudioPacket >> 8, interval, 0, 0,
      7, 0x25, 1, 1, 0, 0, 0,                         //   the rate can be set
      9, 4, kMidiInterface, 0, 2, 1, 3, 0, 3,  // interface 3: MIDI streaming, named by string 3
      7, 0x24, 1, 0x00, 0x01, 65, 0,          //   header, with the length up to the last endpoint descriptor
      6, 0x24, 2, 1, 1, 2,                    //   embedded in jack 1: from the computer
      6, 0x24, 2, 2, 2, 2,                    //   external in jack 2: the MIDI In socket
      9, 0x24, 3, 1, 3, 1, 2, 1, 2,           //   embedded out jack 3, fed by jack 2: to the computer
      9, 0x24, 3, 2, 4, 1, 1, 1, 2,           //   external out jack 4, fed by jack 1: the MIDI Out socket
      9, 5, kOutEndpoint, 2, bulk_low, bulk_high, 0, 0, 0,
      5, 0x25, 1, 1, 1,                       //   carries jack 1
      9, 5, kInEndpoint, 2, bulk_low, bulk_high, 0, 0, 0,
      5, 0x25, 1, 1, 3,                       //   carries jack 3
      9, 4, kSpdifInterface, 0, 0, 1, 2, 0, 0,        // interface 4: recording from S/PDIF, stopped
      9, 4, kSpdifInterface, 1, 1, 1, 2, 0, 0,        //   and running
      7, 0x24, 1, 6, 1, 0x01, 0x00,                   //   PCM from terminal 6
      14, 0x24, 2, 1, 2, 3, 24, 2, 0x44, 0xAC, 0x00, 0x80, 0xBB, 0x00,  // stereo, 24-bit, 44100 or 48000 Hz
      9, 5, kSpdifEndpoint, 0x05, kAudioPacket & 0xFF, kAudioPacket >> 8, interval, 0, 0,
      7, 0x25, 1, 1, 0, 0, 0,                         //   the rate can be set
  };
  c[2] = static_cast<uint8_t>(c.size());
  c[3] = static_cast<uint8_t>(c.size() >> 8);
  return c;
}

inline std::vector<uint8_t> StringDescriptor(uint8_t index) {
  if (index == 0) return {4, 3, 0x09, 0x04};  // English (US)
  const char* text = index == 1 ? "Mbox 2 Open Driver" : index == 2 ? "Mbox 2" : index == 3 ? "Mbox 2 MIDI" : nullptr;
  if (!text) return {};
  std::vector<uint8_t> d = {0, 3};
  for (; *text; ++text) {
    d.push_back(static_cast<uint8_t>(*text));
    d.push_back(0);
  }
  d[0] = static_cast<uint8_t>(d.size());
  return d;
}

}  // namespace mbox2usb
