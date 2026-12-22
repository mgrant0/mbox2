#include "asio/midi_ports.h"

#include <mmsystem.h>

#include <algorithm>

namespace mbox2::asio {
namespace {

// From virtualMIDI's documented interface.
constexpr DWORD kParseRx = 1, kParseTx = 2, kBothDirections = 4 | 8;
constexpr DWORD kMaxSysex = 65535;
constexpr size_t kMaxQueued = 256 * 1024;
using Callback = void(CALLBACK*)(void*, uint8_t*, DWORD, DWORD_PTR);
using CreatePort = void*(CALLBACK*)(const wchar_t*, Callback, DWORD_PTR, DWORD, DWORD);
using ClosePort = void(CALLBACK*)(void*);
using SendData = BOOL(CALLBACK*)(void*, uint8_t*, DWORD);

template <typename T>
T Function(HMODULE dll, const char* name) {
  return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
}

constexpr int kListedMs = 2000;

int CountListed() {
  int count = 0;
  for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
    MIDIINCAPSW caps{};
    if (!midiInGetDevCapsW(i, &caps, sizeof caps) && !wcscmp(caps.szPname, kMidiPortName)) ++count;
  }
  for (UINT i = 0; i < midiOutGetNumDevs(); ++i) {
    MIDIOUTCAPSW caps{};
    if (!midiOutGetDevCapsW(i, &caps, sizeof caps) && !wcscmp(caps.szPname, kMidiPortName)) ++count;
  }
  return count;
}

// Until the input and the output are listed, or neither. Returns the time it took, or -1.
int WaitListed(bool listed) {
  const ULONGLONG begin = GetTickCount64();
  for (;;) {
    const int count = CountListed(), ms = static_cast<int>(GetTickCount64() - begin);
    if (listed ? count >= 2 : count == 0) return ms;
    if (ms >= kListedMs) return -1;
    Sleep(10);
  }
}

}  // namespace

bool MidiPorts::Open(std::string* error) {
  if (port_) return true;
  if (!dll_) dll_ = LoadLibraryExW(L"teVirtualMIDI64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!dll_) {
    *error = "teVirtualMIDI64.dll isn't installed (it comes with loopMIDI)";
    return false;
  }
  const auto create = Function<CreatePort>(dll_, "virtualMIDICreatePortEx2");
  if (!create || !Function<ClosePort>(dll_, "virtualMIDIClosePort") || !Function<SendData>(dll_, "virtualMIDISendData")) {
    *error = "teVirtualMIDI64.dll lacks a function";
    return false;
  }
  port_ = create(kMidiPortName, &MidiPorts::OnData, reinterpret_cast<DWORD_PTR>(this), kMaxSysex,
                 kParseRx | kParseTx | kBothDirections);
  if (!port_) {
    *error = "the port can't be created, Windows error " + std::to_string(GetLastError());
    return false;
  }
  {
    std::lock_guard hold(lock_);
    quit_ = false;
    open_ = true;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }
  thread_ = std::thread([this] { Deliver(); });
  listed_after_ms_ = WaitListed(true);
  return true;
}

void MidiPorts::Close() {
  if (thread_.joinable()) {
    {
      std::lock_guard hold(lock_);
      quit_ = true;
      open_ = false;
    }
    SetEvent(wake_);
    thread_.join();
  }
  if (port_) {
    Function<ClosePort>(dll_, "virtualMIDIClosePort")(port_);
    WaitListed(false);  // or a new port right after this one would be taken for it
  }
  port_ = nullptr;
  if (wake_) CloseHandle(wake_);
  wake_ = nullptr;
  if (dll_) FreeLibrary(dll_);
  dll_ = nullptr;
  outgoing_.clear();
  incoming_.clear();
}

void MidiPorts::Attach(bool attached) {
  std::lock_guard hold(lock_);
  attached_ = attached;
  outgoing_.clear();
}

size_t MidiPorts::TakeOutgoing(uint8_t* data, size_t size) {
  std::lock_guard hold(lock_);
  const size_t count = std::min(size, outgoing_.size());
  std::copy_n(outgoing_.begin(), count, data);
  outgoing_.erase(outgoing_.begin(), outgoing_.begin() + static_cast<std::ptrdiff_t>(count));
  return count;
}

void MidiPorts::PutIncoming(const uint8_t* message, size_t size) {
  {
    std::lock_guard hold(lock_);
    if (!open_) return;
    if (incoming_.size() >= 4096) {
      ++lost_;
      return;
    }
    incoming_.emplace_back(message, message + size);
    SetEvent(wake_);
  }
}

// On the MIDI driver's thread, one whole message at a time.
void CALLBACK MidiPorts::OnData(void*, uint8_t* data, DWORD size, DWORD_PTR self) {
  auto* ports = reinterpret_cast<MidiPorts*>(self);
  if (!data || !size) return;
  std::lock_guard hold(ports->lock_);
  if (!ports->attached_) return;
  if (ports->outgoing_.size() + size > kMaxQueued) {
    ++ports->lost_;
    return;
  }
  ports->outgoing_.insert(ports->outgoing_.end(), data, data + size);
}

void MidiPorts::Deliver() {
  const auto send = Function<SendData>(dll_, "virtualMIDISendData");
  for (;;) {
    std::vector<uint8_t> message;
    {
      std::lock_guard hold(lock_);
      if (quit_) return;
      if (!incoming_.empty()) {
        message = std::move(incoming_.front());
        incoming_.pop_front();
      }
    }
    if (message.empty()) {
      WaitForSingleObject(wake_, INFINITE);
    } else if (!send(port_, message.data(), static_cast<DWORD>(message.size()))) {
      ++lost_;
    }
  }
}

}  // namespace mbox2::asio
