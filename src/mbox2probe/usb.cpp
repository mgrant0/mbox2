#include "usb.h"

#include <cfgmgr32.h>
#include <setupapi.h>
#include <winioctl.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace probe {
namespace {

const GUID kVBoxUsbInterface = {0x00873fdf, 0xcafe, 0x80ee, {0xaa, 0x5e, 0x00, 0xc0, 0x4f, 0xb1, 0x72, 0x0b}};

constexpr DWORD Code(DWORD function) { return CTL_CODE(FILE_DEVICE_UNKNOWN, function, METHOD_BUFFERED, FILE_WRITE_ACCESS); }
constexpr DWORD kGetDevice = Code(0x603);
constexpr DWORD kSendUrb = Code(0x607);
constexpr DWORD kSelectInterface = Code(0x609);
constexpr DWORD kSetConfig = Code(0x60A);
constexpr DWORD kClaimDevice = Code(0x60B);
constexpr DWORD kReleaseDevice = Code(0x60C);
constexpr DWORD kClearEndpoint = Code(0x60E);
constexpr DWORD kGetVersion = Code(0x60F);
constexpr DWORD kAbortEndpoint = Code(0x610);
constexpr uint32_t kDriverMajor = 5;

constexpr uint32_t kTypeIso = 1, kTypeControl = 4;
constexpr uint32_t kIn = 1, kOut = 2;
constexpr uint32_t kShortOk = 1;
constexpr DWORD kControlTimeoutMs = 5000;

std::string Lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
  return text;
}

const char* UsbError(uint32_t error) {
  switch (error) {
    case 1: return "the device refused it (stall)";
    case 2: return "the device didn't respond";
    case 3: return "CRC error";
    case 4: return "not accessed";
    case 5: return "data underrun";
    case 6: return "data overrun";
    default: return "unknown USB error";
  }
}

std::string InterfacePath() {
  std::string path;
  HDEVINFO set = SetupDiGetClassDevsA(&kVBoxUsbInterface, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (set == INVALID_HANDLE_VALUE) return path;
  SP_DEVICE_INTERFACE_DATA item{};
  item.cbSize = sizeof item;
  for (DWORD i = 0; path.empty() && SetupDiEnumDeviceInterfaces(set, nullptr, &kVBoxUsbInterface, i, &item); ++i) {
    DWORD size = 0;
    SetupDiGetDeviceInterfaceDetailA(set, &item, nullptr, 0, &size, nullptr);
    if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A)) continue;
    std::vector<uint64_t> storage(size / 8 + 1);
    auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A*>(storage.data());
    detail->cbSize = sizeof *detail;
    if (!SetupDiGetDeviceInterfaceDetailA(set, &item, detail, size, nullptr, nullptr)) continue;
    if (Lower(detail->DevicePath).find("vid_0dba&pid_3000") != std::string::npos) path = detail->DevicePath;
  }
  SetupDiDestroyDeviceInfoList(set);
  return path;
}

}  // namespace

std::string Win32Text(DWORD error) {
  char buffer[512] = {};
  DWORD length = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, buffer,
                                sizeof buffer, nullptr);
  std::string text(buffer, length);
  while (!text.empty() && strchr("\r\n .", text.back())) text.pop_back();
  return (text.empty() ? "error" : text) + " (" + std::to_string(error) + ")";
}

DeviceState FindDevice() {
  DeviceState state;
  HDEVINFO set = SetupDiGetClassDevsA(nullptr, "USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
  if (set == INVALID_HANDLE_VALUE) return state;
  SP_DEVINFO_DATA dev{};
  dev.cbSize = sizeof dev;
  for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i) {
    char id[MAX_DEVICE_ID_LEN] = {};
    if (!SetupDiGetDeviceInstanceIdA(set, &dev, id, sizeof id, nullptr)) continue;
    if (Lower(id).find("usb\\vid_0dba&pid_3000\\") != 0) continue;  // the device, not a composite child
    state.present = true;
    state.instance = id;
    char service[256] = {};
    SetupDiGetDeviceRegistryPropertyA(set, &dev, SPDRP_SERVICE, nullptr, reinterpret_cast<BYTE*>(service),
                                      sizeof service - 1, nullptr);
    state.service = service;
    ULONG status = 0, problem = 0;
    if (CM_Get_DevNode_Status(&status, &problem, dev.DevInst, 0) == CR_SUCCESS && (status & DN_HAS_PROBLEM)) {
      state.problem = problem;
    }
    break;
  }
  SetupDiDestroyDeviceInfoList(set);
  return state;
}

bool Device::Open(std::string* error) {
  Close();
  const std::string path = InterfacePath();
  if (path.empty()) {
    *error = "the VBoxUSB driver isn't running on the Mbox 2";
    return false;
  }
  file_ = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                      OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  if (file_ == INVALID_HANDLE_VALUE) {
    *error = "opening the device: " + Win32Text(GetLastError());
    return false;
  }
  event_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
  port_ = CreateIoCompletionPort(file_, nullptr, 0, 1);
  if (!event_ || !port_) {
    *error = Win32Text(GetLastError());
    Close();
    return false;
  }
  uint32_t version[2] = {};
  if (!Call(kGetVersion, nullptr, 0, version, sizeof version, error)) {
    *error = "driver version: " + *error;
    Close();
    return false;
  }
  if (version[0] != kDriverMajor) {
    *error = "unsupported VBoxUSB interface version " + std::to_string(version[0]);
    Close();
    return false;
  }
  uint8_t claim[2] = {};
  if (!Call(kClaimDevice, claim, sizeof claim, claim, sizeof claim, error)) {
    *error = "claiming the device: " + *error;
    Close();
    return false;
  }
  if (!claim[1]) {
    *error = "another program (or WSL) is using the device";
    Close();
    return false;
  }
  uint64_t monitor = 0;  // unused, but this request also makes the driver look up the device's speed
  if (!Call(kGetDevice, &monitor, sizeof monitor, &monitor, sizeof monitor, error)) {
    *error = "device speed: " + *error;
    Close();
    return false;
  }
  return true;
}

void Device::Close() {
  if (file_ != INVALID_HANDLE_VALUE) {
    std::string ignored;
    if (event_) {
      uint8_t release[2] = {};
      Call(kReleaseDevice, release, sizeof release, nullptr, 0, &ignored);
    }
    CloseHandle(file_);
  }
  if (port_) CloseHandle(port_);
  if (event_) CloseHandle(event_);
  file_ = INVALID_HANDLE_VALUE;
  port_ = event_ = nullptr;
}

bool Device::Call(DWORD code, void* in, DWORD in_size, void* out, DWORD out_size, std::string* error) {
  OVERLAPPED overlapped{};
  ResetEvent(event_);
  // The low bit keeps this completion out of the completion port, which is for the transfers Wait() returns.
  overlapped.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<uintptr_t>(event_) | 1);
  DWORD done = 0;
  if (!DeviceIoControl(file_, code, in, in_size, out, out_size, nullptr, &overlapped) &&
      GetLastError() != ERROR_IO_PENDING) {
    *error = Win32Text(GetLastError());
    return false;
  }
  if (WaitForSingleObject(event_, kControlTimeoutMs) != WAIT_OBJECT_0) {
    CancelIoEx(file_, &overlapped);
    GetOverlappedResult(file_, &overlapped, &done, TRUE);  // the buffers are ours again only after this
    *error = "timed out";
    return false;
  }
  if (!GetOverlappedResult(file_, &overlapped, &done, FALSE)) {
    *error = Win32Text(GetLastError());
    return false;
  }
  return true;
}

bool Device::Control(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index, std::vector<uint8_t>* data,
                     std::string* error) {
  if ((request_type & 0x7F) == 0x21) {
    *error = "refused by this program: class request to an interface";
    return false;
  }
  const bool in = (request_type & 0x80) != 0;
  const uint16_t length = static_cast<uint16_t>(data->size());
  std::vector<uint8_t> buffer(8 + length);
  buffer[0] = request_type;
  buffer[1] = request;
  buffer[2] = static_cast<uint8_t>(value);
  buffer[3] = static_cast<uint8_t>(value >> 8);
  buffer[4] = static_cast<uint8_t>(index);
  buffer[5] = static_cast<uint8_t>(index >> 8);
  buffer[6] = static_cast<uint8_t>(length);
  buffer[7] = static_cast<uint8_t>(length >> 8);
  if (!in) std::copy(data->begin(), data->end(), buffer.begin() + 8);
  Urb urb{};
  urb.type = kTypeControl;
  urb.direction = in ? kIn : kOut;
  urb.flags = kShortOk;
  urb.length = buffer.size();
  urb.buffer = buffer.data();
  if (!Call(kSendUrb, &urb, sizeof urb, &urb, sizeof urb, error)) return false;
  if (urb.error) {
    *error = UsbError(urb.error);
    return false;
  }
  if (in) {
    const size_t got = urb.length > 8 ? static_cast<size_t>(urb.length) - 8 : 0;
    data->assign(buffer.begin() + 8, buffer.begin() + 8 + std::min<size_t>(got, length));
  }
  return true;
}

bool Device::SetConfiguration(uint8_t value, std::string* error) {
  return Call(kSetConfig, &value, 1, nullptr, 0, error);
}

bool Device::SelectAlternate(uint8_t interface_number, uint8_t alternate, std::string* error) {
  uint8_t request[2] = {interface_number, alternate};
  return Call(kSelectInterface, request, sizeof request, nullptr, 0, error);
}

bool Device::Abort(uint8_t address, std::string* error) {
  return Call(kAbortEndpoint, &address, 1, nullptr, 0, error);
}

bool Device::Clear(uint8_t address, std::string* error) {
  return Call(kClearEndpoint, &address, 1, nullptr, 0, error);
}

bool Device::SubmitIn(IsoTransfer* transfer, uint16_t packet_bytes, int packets, std::string* error) {
  transfer->data.resize(size_t{packet_bytes} * packets);
  transfer->urb = Urb{};
  transfer->urb.length = transfer->data.size();
  for (int i = 0; i < packets; ++i) {
    transfer->urb.packets[i].length = packet_bytes;
    transfer->urb.packets[i].offset = static_cast<uint16_t>(packet_bytes * i);
  }
  return Submit(transfer, kTypeIso, packets, error);
}

bool Device::SubmitOut(IsoTransfer* transfer, uint32_t bytes, int packets, std::string* error) {
  transfer->urb.length = bytes;
  return Submit(transfer, kTypeIso, packets, error);
}

bool Device::SubmitPipe(IsoTransfer* transfer, uint32_t type, uint32_t bytes, std::string* error) {
  if (transfer->data.size() < bytes) transfer->data.resize(bytes);
  transfer->urb = Urb{};
  transfer->urb.length = bytes;
  return Submit(transfer, type, 0, error);
}

bool Device::Submit(IsoTransfer* transfer, uint32_t type, int packets, std::string* error) {
  Urb& urb = transfer->urb;
  urb.type = type;
  urb.endpoint = transfer->address & 0x0F;
  urb.direction = transfer->address & 0x80 ? kIn : kOut;
  urb.flags = kShortOk;
  urb.error = 0;
  urb.buffer = transfer->data.data();
  urb.packet_count = static_cast<uint32_t>(packets);
  transfer->overlapped = OVERLAPPED{};
  if (!DeviceIoControl(file_, kSendUrb, &urb, sizeof urb, &urb, sizeof urb, nullptr, &transfer->overlapped) &&
      GetLastError() != ERROR_IO_PENDING) {
    *error = Win32Text(GetLastError());
    return false;
  }
  return true;
}

IsoTransfer* Device::Wait(DWORD timeout_ms, DWORD* status) {
  DWORD bytes = 0;
  ULONG_PTR key = 0;
  OVERLAPPED* overlapped = nullptr;
  *status = GetQueuedCompletionStatus(port_, &bytes, &key, &overlapped, timeout_ms) ? ERROR_SUCCESS : GetLastError();
  return reinterpret_cast<IsoTransfer*>(overlapped);
}

}  // namespace probe
