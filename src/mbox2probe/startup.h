// The startup sequence of a full-size Mbox 2 on Avid's firmware, as Linux does it (snd_usb_mbox2_boot_quirk and
// mbox2_setup_48_24_magic in sound/usb/quirks.c). Shared by mbox2probe and the ASIO driver.
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "usb.h"

namespace probe {

inline std::string Hex(const std::vector<uint8_t>& data) {
  std::string text;
  char byte[4];
  for (uint8_t b : data) {
    std::snprintf(byte, sizeof byte, "%02X ", b);
    text += byte;
  }
  return text;
}

// Only with every interface on alternate 0, as Linux does it. It ignores errors here, so they're only logged.
inline void SetRate(Device* device, const std::function<void(const std::string&)>& log, int hz) {
  char text[64];
  for (int endpoint : {0x85, 0x86, 0x03}) {
    std::vector<uint8_t> rate = {static_cast<uint8_t>(hz), static_cast<uint8_t>(hz >> 8), static_cast<uint8_t>(hz >> 16)};
    std::string refused;
    const bool ok = device->Control(0x22, 0x01, 0x0100, static_cast<uint16_t>(endpoint), &rate, &refused);
    std::snprintf(text, sizeof text, "set %d Hz on endpoint %02X: ", hz, endpoint);
    log(text + (ok ? std::string("accepted") : refused));
  }
}

// Takes about 3 s after the device was plugged in, 0.1 s later on. `log` gets a line per step. Linux only ever sets 48000 Hz.
inline bool StartMbox2(Device* device, const std::function<void(const std::string&)>& log, std::string* error, int hz = 48000) {
  constexpr int kConfigBytes = 646;  // Avid's configuration descriptor; Linux checks for it too
  auto fail = [&](const char* what) {
    *error = std::string(what) + ": " + *error;
    return false;
  };
  std::vector<uint8_t> descriptor(18), config(9);
  if (!device->Control(0x80, 6, 0x0100, 0, &descriptor, error)) return fail("device descriptor");
  if (!device->Control(0x80, 6, 0x0200, 0, &config, error)) return fail("configuration descriptor");
  if (descriptor.size() < 18 || config.size() < 9) {
    *error = "the device sent short descriptors";
    return false;
  }
  const int vendor = descriptor[8] | descriptor[9] << 8, product = descriptor[10] | descriptor[11] << 8;
  const int total = config[2] | config[3] << 8;
  char text[128];
  std::snprintf(text, sizeof text, "device %04X:%04X, firmware %x.%02x, configuration %d bytes", vendor, product,
                descriptor[13], descriptor[12], total);
  log(text);
  if (vendor != 0x0DBA || product != 0x3000 || total != kConfigBytes) {
    *error = "not a full-size Mbox 2 on a known Avid firmware";
    return false;
  }
  if (!device->SetConfiguration(1, error)) return fail("set configuration");

  bool ready = false;
  for (int attempt = 0; attempt < 10 && !ready; ++attempt) {
    Sleep(attempt ? 500 : 50);
    std::vector<uint8_t> reply(18);
    if (!device->Control(0xC0, 0x85, 0x0001, 0, &reply, error)) return fail("startup request");
    log("startup reply: " + Hex(reply));
    if (reply.empty() || (reply[0] != 1 && reply[0] != 2)) {
      *error = "unknown startup reply";
      return false;
    }
    ready = reply[0] == 2;
  }
  if (!ready) {
    *error = "the device didn't report ready; replug it";
    return false;
  }
  descriptor.assign(18, 0);
  if (!device->Control(0x80, 6, 0x0100, 0, &descriptor, error)) return fail("device descriptor after startup");
  if (!device->SetConfiguration(1, error)) return fail("set configuration after startup");
  SetRate(device, log, hz);
  log("Mbox 2 started.");
  return true;
}

}  // namespace probe
