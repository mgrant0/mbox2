// Adapted from src/asio/driver.cpp in ItsMeATaco/mbox2-mini-open-firmware, the Mini's driver.
#include "asio/driver.h"

#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <new>

#include "asio/log.h"
#include "asio/midi_ports.h"
#include "asio/names.h"

namespace mbox2::asio {
namespace {

int64_t QpcNanoseconds() {
  static const int64_t frequency = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
  }();
  LARGE_INTEGER count;
  QueryPerformanceCounter(&count);
  return count.QuadPart / frequency * 1'000'000'000 + count.QuadPart % frequency * 1'000'000'000 / frequency;
}

template <typename T>
void Split(int64_t value, T* out) {
  out->hi = static_cast<unsigned long>(static_cast<uint64_t>(value) >> 32);
  out->lo = static_cast<unsigned long>(static_cast<uint64_t>(value) & 0xFFFFFFFFu);
}

// HKCU Software\Mbox2FullAsio BufferFrames, else the default.
long PreferredFrames() {
  DWORD value = 0, size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"BufferFrames", RRF_RT_REG_DWORD, nullptr, &value, &size) !=
          ERROR_SUCCESS ||
      !BufferAllowed(static_cast<long>(value))) {
    return kDefaultFrames;
  }
  return static_cast<long>(value);
}

// Shared by the DLL's driver objects: hosts may make a new one before they release the old one.
std::mutex g_midi_lock;
int g_midi_users = 0;
std::thread g_midi_opener;
HANDLE g_midi_stop = nullptr;
MidiPorts& Midi() {
  static auto* ports = new MidiPorts;  // never destroyed: at process exit its thread would already be gone
  return *ports;
}

// Ableton Live lists the MIDI ports before it loads this driver, and again some 4 s after a port appears, but not if it
// appears while Live is still loading. So the port waits until the host's window has answered promptly for this long.
constexpr int kIdleMs = 8000, kIdleStepMs = 250;

void OpenMidiWhenIdle(HWND window) {
  for (int idle = 0; idle < kIdleMs;) {
    if (WaitForSingleObject(g_midi_stop, kIdleStepMs) == WAIT_OBJECT_0) return;
    DWORD_PTR ignored = 0;
    const bool answers = !IsWindow(window) || SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, &ignored);
    idle = answers ? idle + kIdleStepMs : 0;
  }
  std::string error;
  if (Midi().Open(&error)) {
    Log("MIDI ports ready, listed after %d ms", Midi().listed_after_ms());
  } else {
    Log("no MIDI ports: %s", error.c_str());
  }
}

void AddMidiUser(HWND window) {
  std::lock_guard hold(g_midi_lock);
  if (g_midi_users++) return;
  g_midi_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_midi_opener = std::thread([window] { OpenMidiWhenIdle(window); });
}

void RemoveMidiUser() {
  std::lock_guard hold(g_midi_lock);
  if (--g_midi_users) return;
  SetEvent(g_midi_stop);
  g_midi_opener.join();
  CloseHandle(g_midi_stop);
  Midi().Close();
}

}  // namespace

HRESULT Driver::Create(REFIID riid, void** object) {
  auto* driver = new (std::nothrow) Driver;
  if (!driver) return E_OUTOFMEMORY;
  const HRESULT hr = driver->QueryInterface(riid, object);
  driver->Release();
  return hr;
}

Driver::Driver() { ModuleAddRef(); }

Driver::~Driver() {
  disposeBuffers();
  if (initialized_) {
    RemoveMidiUser();
    Log("driver released");
  }
  ModuleRelease();
}

STDMETHODIMP Driver::QueryInterface(REFIID riid, void** object) {
  if (!object) return E_POINTER;
  // Hosts ask for the driver's CLSID as the interface (the ASIO SDK's asiolist.cpp does).
  if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, kClsid)) {
    *object = static_cast<IASIO*>(this);
    AddRef();
    return S_OK;
  }
  *object = nullptr;
  return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) Driver::AddRef() { return refs_.fetch_add(1) + 1; }

STDMETHODIMP_(ULONG) Driver::Release() {
  const ULONG remaining = refs_.fetch_sub(1) - 1;
  if (remaining == 0) delete this;
  return remaining;
}

ASIOBool Driver::init(void* sys_handle) {
  window_ = static_cast<HWND>(sys_handle);
  if (initialized_) return ASIOTrue;
  if (!engine_.Find(&error_)) {
    Log("init: %s", error_.c_str());
    return ASIOFalse;
  }
  initialized_ = true;
  error_.clear();
  Log("init");
  AddMidiUser(window_);
  return ASIOTrue;
}

void Driver::getDriverName(char* name) { strcpy_s(name, 32, kDriverName); }

long Driver::getDriverVersion() { return kDriverVersion; }

void Driver::getErrorMessage(char* string) {
  strncpy_s(string, 124, error_.empty() ? "No error." : error_.c_str(), _TRUNCATE);
}

ASIOError Driver::start() {
  if (!callbacks_) return ASE_InvalidMode;
  if (engine_.lost() || !engine_.is_open()) {
    error_ = "The Mbox was disconnected. Reset the driver in your DAW's audio settings.";
    return ASE_HWMalfunction;
  }
  if (started_) return ASE_OK;
  half_ = 0;
  time_offset_ns_ = static_cast<int64_t>(timeGetTime()) * 1'000'000 - QpcNanoseconds();
  switch_position_ = 0;
  switch_time_ns_ = QpcNanoseconds() + time_offset_ns_;
  started_ = true;
  engine_.Start();
  Log("start");
  return ASE_OK;
}

ASIOError Driver::stop() {
  if (!started_) return ASE_OK;
  engine_.Stop();
  started_ = false;
  const Engine::Stats s = engine_.stats();
  Log("stop after %llu callbacks: output ran dry %llu, input packets lost %llu, max process %.0f us", s.callbacks,
      s.late_periods, s.capture_gaps, s.max_process_us);
  return ASE_OK;
}

ASIOError Driver::getChannels(long* inputs, long* outputs) {
  if (!initialized_) return ASE_NotPresent;
  if (inputs) *inputs = kInputs;
  if (outputs) *outputs = kChannels;
  return ASE_OK;
}

ASIOError Driver::getLatencies(long* input, long* output) {
  if (!initialized_) return ASE_NotPresent;
  const int frames = callbacks_ ? frames_ : PreferredFrames();
  if (input) *input = engine_.input_latency(frames);
  if (output) *output = engine_.output_latency(frames);
  return ASE_OK;
}

ASIOError Driver::getBufferSize(long* min_size, long* max_size, long* preferred, long* granularity) {
  if (!initialized_) return ASE_NotPresent;
  if (min_size) *min_size = kMinFrames;
  if (max_size) *max_size = kMaxFrames;
  if (preferred) *preferred = PreferredFrames();
  if (granularity) *granularity = kGranularity;
  return ASE_OK;
}

ASIOError Driver::canSampleRate(ASIOSampleRate rate) {
  if (!initialized_) return ASE_NotPresent;
  return rate == kRate ? ASE_OK : ASE_NoClock;
}

ASIOError Driver::getSampleRate(ASIOSampleRate* rate) {
  if (!initialized_) return ASE_NotPresent;
  if (!rate) return ASE_InvalidParameter;
  *rate = kRate;
  return ASE_OK;
}

ASIOError Driver::setSampleRate(ASIOSampleRate rate) { return canSampleRate(rate); }

ASIOError Driver::getClockSources(ASIOClockSource* clocks, long* count) {
  if (!clocks || !count || *count < 1) return ASE_InvalidParameter;
  const long sources = std::min(*count, 2L);
  for (long i = 0; i < sources; ++i) {
    clocks[i] = {};
    clocks[i].index = i;
    clocks[i].associatedChannel = i ? kChannels : -1;
    clocks[i].associatedGroup = i ? 0 : -1;
    clocks[i].isCurrentSource = i == static_cast<long>(SavedClock()) ? ASIOTrue : ASIOFalse;
    strcpy_s(clocks[i].name, i ? "S/PDIF" : "Internal");
  }
  *count = sources;
  return ASE_OK;
}

ASIOError Driver::setClockSource(long reference) {
  if (reference < 0 || reference > 1) return ASE_InvalidParameter;
  const Clock clock = static_cast<Clock>(reference);
  if (clock == SavedClock()) return ASE_OK;
  if (!SaveClock(clock)) return ASE_HWMalfunction;
  Log("clock source set to %s", clock == Clock::kSpdif ? "S/PDIF" : "internal");
  if (callbacks_) Tell(kAsioResetRequest);  // it takes effect when the buffers are created again
  return ASE_OK;
}

ASIOError Driver::getSamplePosition(ASIOSamples* position, ASIOTimeStamp* timestamp) {
  if (!started_) return ASE_SPNotAdvancing;
  if (position) Split(switch_position_.load(), position);
  if (timestamp) Split(switch_time_ns_.load(), timestamp);
  return ASE_OK;
}

ASIOError Driver::getChannelInfo(ASIOChannelInfo* info) {
  if (!initialized_) return ASE_NotPresent;
  if (!info || info->channel < 0) return ASE_InvalidParameter;
  const bool input = info->isInput != ASIOFalse;
  if (info->channel >= (input ? kInputs : kChannels)) return ASE_InvalidParameter;
  info->isActive = (input ? inputs_ : outputs_)[info->channel][0] ? ASIOTrue : ASIOFalse;
  info->channelGroup = 0;
  info->type = ASIOSTInt24LSB;
  if (input && info->channel >= kChannels) {
    snprintf(info->name, sizeof info->name, "S/PDIF %c", info->channel == kChannels ? 'L' : 'R');
  } else {
    snprintf(info->name, sizeof info->name, "%s %ld", input ? "Input" : "Output", info->channel + 1);
  }
  return ASE_OK;
}

ASIOError Driver::createBuffers(ASIOBufferInfo* infos, long count, long frames, ASIOCallbacks* callbacks) {
  if (!initialized_) return ASE_NotPresent;
  if (callbacks_) disposeBuffers();
  if (!infos || !callbacks || count < 1) return ASE_InvalidMode;
  if (!BufferAllowed(frames)) {
    char text[124];
    snprintf(text, sizeof text, "Buffer size %ld isn't supported: pick %d to %d in steps of %d.", frames, kMinFrames,
             kMaxFrames, kGranularity);
    error_ = text;
    Log("createBuffers: %s", text);
    return ASE_InvalidMode;
  }
  for (long i = 0; i < count; ++i) {
    if (infos[i].channelNum < 0 || infos[i].channelNum >= (infos[i].isInput ? kInputs : kChannels)) return ASE_InvalidMode;
  }

  const size_t half = static_cast<size_t>(frames) * kSampleBytes;
  memory_.assign(2 * half * static_cast<size_t>(count), 0);
  uint8_t* next = memory_.data();
  for (long i = 0; i < count; ++i) {
    void* (&slot)[2] = (infos[i].isInput ? inputs_ : outputs_)[infos[i].channelNum];
    for (int h = 0; h < 2; ++h) {
      slot[h] = next;
      infos[i].buffers[h] = next;
      next += half;
    }
  }

  callbacks_ = callbacks;
  frames_ = frames;
  time_info_ = HostSupports(kAsioSupportsTimeInfo) && callbacks->asioMessage(kAsioSupportsTimeInfo, 0, nullptr, nullptr) == 1;
  if (!engine_.Open(frames, inputs_[kChannels][0] || inputs_[kChannels + 1][0], &Midi(), this, &error_)) {
    disposeBuffers();
    return ASE_HWMalfunction;
  }
  error_.clear();
  Log("createBuffers: %ld channels, %ld frames (%.2f ms), %s; latencies in %d, out %d frames", count, frames,
      frames * 1000.0 / kRate, time_info_ ? "time info" : "plain bufferSwitch", engine_.input_latency(frames),
      engine_.output_latency(frames));
  return ASE_OK;
}

ASIOError Driver::disposeBuffers() {
  if (!callbacks_) return ASE_InvalidMode;
  stop();
  engine_.Close();
  for (auto& channel : inputs_) channel[0] = channel[1] = nullptr;
  for (auto& channel : outputs_) channel[0] = channel[1] = nullptr;
  memory_.clear();
  callbacks_ = nullptr;
  return ASE_OK;
}

ASIOError Driver::controlPanel() {
  wchar_t text[1536], choice[512];
  const bool follow = SavedClock() == Clock::kSpdif;
  swprintf_s(choice,
             follow ? L"S/PDIF input: ON. The Mbox 2 follows the clock of the device connected to it, which must run at "
                      L"48 kHz.\n\nTurn the S/PDIF input off and use the Mbox 2's own clock?"
                    : L"S/PDIF input: OFF (inputs 3 and 4 are silent). The Mbox 2 uses its own clock.\n\nTurn the S/PDIF "
                      L"input on? The Mbox 2 then follows the clock of the device connected to it, which must run at "
                      L"48 kHz. Don't connect the Mbox 2's S/PDIF out to its own S/PDIF in.");
  if (callbacks_) {
    const Engine::Stats s = engine_.stats();
    const int in = engine_.input_latency(frames_), out = engine_.output_latency(frames_);
    swprintf_s(text,
               L"Buffer: %ld samples (%.1f ms) at 48 kHz. Pick the size in your DAW's audio settings.\n"
               L"Latency: input %d, output %d samples (%.1f ms round trip, estimated).\n\n"
               L"Since start: %llu buffers. Output ran dry %llu times, %llu input packets lost.\n\n"
               L"Log: %%LOCALAPPDATA%%\\%s\\driver.log\n\n%s",
               frames_, frames_ * 1000.0 / kRate, in, out, (in + out) * 1000.0 / kRate, s.callbacks, s.late_periods,
               s.capture_gaps, kLogFolder, choice);
  } else {
    swprintf_s(text, L"Buffer sizes: %d to %d samples in steps of %d, at 48 kHz.\n\nLog: %%LOCALAPPDATA%%\\%s\\driver.log\n\n%s",
               kMinFrames, kMaxFrames, kGranularity, kLogFolder, choice);
  }
  if (MessageBoxW(window_, text, kRegistryName, MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION) == IDYES) {
    return setClockSource(static_cast<long>(follow ? Clock::kInternal : Clock::kSpdif));
  }
  return ASE_OK;
}

ASIOError Driver::future(long selector, void* opt) {
  switch (selector) {
    case kAsioCanTimeInfo:
      return ASE_SUCCESS;
    case kFutureGetStats:
      if (!opt) return ASE_InvalidParameter;
      *static_cast<Engine::Stats*>(opt) = engine_.stats();
      return ASE_SUCCESS;
    default:
      return ASE_InvalidParameter;
  }
}

ASIOError Driver::outputReady() { return ASE_NotPresent; }

bool Driver::HostSupports(long selector) const {
  return callbacks_ && callbacks_->asioMessage &&
         callbacks_->asioMessage(kAsioSelectorSupported, selector, nullptr, nullptr) == 1;
}

void Driver::Process(const uint8_t* input, const uint8_t* spdif, uint8_t* output, int frames, int64_t position, int64_t time_ns) {
  const int half = half_;
  for (int c = 0; c < kInputs; ++c) {
    auto* in = static_cast<uint8_t*>(inputs_[c][half]);
    const uint8_t* source = c < kChannels ? input : spdif;
    if (!in || !source) continue;  // no source: the buffer keeps the silence it was created with
    const uint8_t* src = source + static_cast<size_t>(c % kChannels) * kSampleBytes;
    for (int f = 0; f < frames; ++f, src += kFrameBytes) memcpy(in + static_cast<size_t>(f) * kSampleBytes, src, kSampleBytes);
  }

  const int64_t system_ns = time_ns + time_offset_ns_;
  switch_position_ = position;
  switch_time_ns_ = system_ns;
  if (time_info_) {
    ASIOTime time{};
    time.timeInfo.speed = 1.0;
    Split(system_ns, &time.timeInfo.systemTime);
    Split(position, &time.timeInfo.samplePosition);
    time.timeInfo.sampleRate = kRate;
    time.timeInfo.flags = kSystemTimeValid | kSamplePositionValid | kSampleRateValid;
    callbacks_->bufferSwitchTimeInfo(&time, half, ASIOTrue);
  } else {
    callbacks_->bufferSwitch(half, ASIOTrue);
  }

  // The host filled this half's output buffers in the callback; it starts playing at the next period.
  for (int c = 0; c < kChannels; ++c) {
    const auto* out = static_cast<const uint8_t*>(outputs_[c][half]);
    uint8_t* dst = output + static_cast<size_t>(c) * kSampleBytes;
    for (int f = 0; f < frames; ++f, dst += kFrameBytes) {
      if (out) {
        memcpy(dst, out + static_cast<size_t>(f) * kSampleBytes, kSampleBytes);
      } else {
        memset(dst, 0, kSampleBytes);
      }
    }
  }
  half_ = 1 - half;
}

void Driver::Tell(long selector) {
  if (HostSupports(selector)) callbacks_->asioMessage(selector, 0, nullptr, nullptr);
}

void Driver::DeviceLost() {
  error_ = "The Mbox was disconnected or taken over. Reset the driver in your DAW's audio settings.";
  Log("device lost; asking the host for a reset");
  Tell(kAsioResetRequest);
}

}  // namespace mbox2::asio
