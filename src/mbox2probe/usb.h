// USB access to the full-size Mbox 2 (0DBA:3000, Avid firmware) through VBoxUSB, the signed driver that usbipd-win
// installs ("usbipd bind --force" puts it on the device).
//
// WinUSB can't be used: it is built on KMDF, which refuses to start a device whose alternate settings aren't
// numbered 0..n without gaps (STATUS_INVALID_DEVICE_REQUEST, Device Manager code 10; fxusbinterface.cpp in
// github.com/microsoft/Windows-Driver-Frameworks). The Mbox 2's are 0, 2, 3. VBoxUSB is a plain WDM driver without
// that check. Its interface is declared in VirtualBox's include/VBox/usblib-win.h.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace probe {

constexpr uint32_t kBulk = 2, kInterrupt = 3;  // transfer types for SubmitPipe
constexpr int kIsoPackets = 8;  // VBoxUSB's limit per transfer; one packet per 1 ms frame at full speed

#pragma pack(push, 4)
struct IsoPacket {
  uint16_t length;  // in: size, out: bytes transferred
  uint16_t offset;
  uint32_t status;  // out: 0 = OK
};
struct Urb {
  uint32_t type;  // 1 isochronous, 2 bulk, 3 interrupt, 4 control with the setup packet in front of the data
  uint32_t endpoint;  // number without the direction bit
  uint32_t direction;  // 0 setup, 1 in, 2 out
  uint32_t flags;  // 1 = a short transfer is fine
  uint32_t error;  // out: 0 = OK, 1 = stall, 2 = not responding...
  uint64_t length;
  void* buffer;
  uint32_t packet_count;
  IsoPacket packets[kIsoPackets];
};
#pragma pack(pop)
static_assert(sizeof(void*) == 8, "64-bit only");
static_assert(sizeof(Urb) == 104, "USBSUP_URB layout");

std::string Win32Text(DWORD error);

// One isochronous, bulk or interrupt transfer in flight. It must stay where it is until its completion arrives.
struct IsoTransfer {
  OVERLAPPED overlapped{};  // first member: completions are mapped back from it
  Urb urb{};
  uint8_t address = 0;  // endpoint address with the direction bit
  std::vector<uint8_t> data;
};

struct DeviceState {
  bool present = false;
  std::string instance;
  std::string service;  // bound driver
  unsigned long problem = 0;  // Device Manager code
};
DeviceState FindDevice();

class Device {
 public:
  Device() = default;
  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;
  ~Device() { Close(); }

  bool Open(std::string* error);
  void Close();

  // Control transfer on endpoint 0; for IN requests *data is resized to what arrived. Class requests to an
  // interface are refused: this program needs none, and on interface 0 they'd be Avid's firmware update (DFU).
  bool Control(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index, std::vector<uint8_t>* data,
               std::string* error);
  bool SetConfiguration(uint8_t value, std::string* error);
  bool SelectAlternate(uint8_t interface_number, uint8_t alternate, std::string* error);
  bool Abort(uint8_t address, std::string* error);
  // After a failed transfer Windows refuses all others to that endpoint until this. None may be in flight there.
  bool Clear(uint8_t address, std::string* error);

  // Isochronous transfers. Call from one thread: VBoxUSB assigns frame numbers in submission order.
  // For OUT the caller fills data and the packets' length and offset; for IN, Submit lays out packet_bytes each.
  bool SubmitIn(IsoTransfer* transfer, uint16_t packet_bytes, int packets, std::string* error);
  bool SubmitOut(IsoTransfer* transfer, uint32_t bytes, int packets, std::string* error);
  // Type kBulk or kInterrupt. For OUT the first `bytes` of data are sent; for IN, up to that many arrive and
  // urb.length says how many. An IN transfer stays in flight until there is data or Abort().
  bool SubmitPipe(IsoTransfer* transfer, uint32_t type, uint32_t bytes, std::string* error);
  // The next finished transfer, or null after timeout_ms. *status is the Win32 result.
  IsoTransfer* Wait(DWORD timeout_ms, DWORD* status);

 private:
  bool Call(DWORD code, void* in, DWORD in_size, void* out, DWORD out_size, std::string* error);
  bool Submit(IsoTransfer* transfer, uint32_t type, int packets, std::string* error);

  HANDLE file_ = INVALID_HANDLE_VALUE;
  HANDLE port_ = nullptr;
  HANDLE event_ = nullptr;
};

}  // namespace probe
