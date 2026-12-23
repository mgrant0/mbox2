// Adapted from src/asio/driver.cpp in ItsMeATaco/mbox2-mini-open-firmware, the Mini's driver.
#include "asio/driver.h"

#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

#include "asio/log.h"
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

// HKCU Software\Mbox2Usb BufferFrames, else the default.
long PreferredFrames() {
  DWORD value = 0, size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"BufferFrames", RRF_RT_REG_DWORD, nullptr, &value, &size) !=
          ERROR_SUCCESS ||
      !LinkFramesAllowed(static_cast<long>(value))) {
    return kDefaultFrames;
  }
  return static_cast<long>(value);
}

bool RateAllowed(double rate) { return rate == kRate || rate == kOtherRate; }

// Whether inputs 3 and 4 are on, and with them the clock of the device connected to S/PDIF in: the Mbox 2 can't do one without
// the other.
bool SavedSpdif() {
  DWORD value = 0, size = sizeof value;
  RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"ClockSource", RRF_RT_REG_DWORD, nullptr, &value, &size);
  return value == 1;
}

// The last rate a host set, for hosts that ask before they set one.
int SavedRate() {
  DWORD value = 0, size = sizeof value;
  RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"SampleRate", RRF_RT_REG_DWORD, nullptr, &value, &size);
  return RateAllowed(value) ? static_cast<int>(value) : kRate;
}

}  // namespace

HRESULT Driver::Create(REFIID riid, void** object) {
  auto* driver = new (std::nothrow) Driver;
  if (!driver) return E_OUTOFMEMORY;
  const HRESULT hr = driver->QueryInterface(riid, object);
  driver->Release();
  return hr;
}

Driver::Driver() : rate_(SavedRate()) { ModuleAddRef(); }

Driver::~Driver() {
  disposeBuffers();
  if (initialized_) {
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
  if (const int other = engine_.OtherRate()) rate_ = other;
  Log("init");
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
  const StreamStats s = engine_.stats();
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
  if (min_size) *min_size = kSharedBlock;
  if (max_size) *max_size = kMaxFrames;
  if (preferred) *preferred = PreferredFrames();
  if (granularity) *granularity = kSharedBlock;
  return ASE_OK;
}

ASIOError Driver::canSampleRate(ASIOSampleRate rate) {
  if (!initialized_) return ASE_NotPresent;
  if (!RateAllowed(rate)) return ASE_NoClock;
  // The Mbox 2 has one clock for all.
  const int other = engine_.OtherRate();
  if (!other || rate == other) return ASE_OK;
  error_ = std::string("Another music program uses the Mbox 2 at ") + (other == kRate ? "48" : "44.1") + " kHz.";
  return ASE_NoClock;
}

ASIOError Driver::getSampleRate(ASIOSampleRate* rate) {
  if (!initialized_) return ASE_NotPresent;
  if (!rate) return ASE_InvalidParameter;
  *rate = rate_;
  return ASE_OK;
}

ASIOError Driver::setSampleRate(ASIOSampleRate rate) {
  if (const ASIOError error = canSampleRate(rate); error != ASE_OK) return error;
  if (rate == rate_) return ASE_OK;
  rate_ = static_cast<int>(rate);
  const DWORD value = static_cast<DWORD>(rate_);
  RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"SampleRate", REG_DWORD, &value, sizeof value);
  Log("sample rate set to %d", rate_);
  if (callbacks_) Tell(kAsioResetRequest);  // it takes effect when the buffers are created again
  return ASE_OK;
}

ASIOError Driver::getClockSources(ASIOClockSource* clocks, long* count) {
  if (!clocks || !count || *count < 1) return ASE_InvalidParameter;
  *count = std::min(*count, 2L);
  for (long i = 0; i < *count; ++i) {
    clocks[i] = {};
    clocks[i].index = i;
    clocks[i].associatedChannel = i ? kChannels : -1;
    clocks[i].associatedGroup = i ? 0 : -1;
    clocks[i].isCurrentSource = (i == 1) == SavedSpdif() ? ASIOTrue : ASIOFalse;
    strcpy_s(clocks[i].name, i ? "S/PDIF" : "Internal");
  }
  return ASE_OK;
}

ASIOError Driver::setClockSource(long reference) {
  if (reference < 0 || reference > 1) return ASE_InvalidParameter;
  if ((reference == 1) == SavedSpdif()) return ASE_OK;
  const DWORD value = static_cast<DWORD>(reference);
  if (RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"ClockSource", REG_DWORD, &value, sizeof value) != ERROR_SUCCESS) return ASE_HWMalfunction;
  Log("S/PDIF input %s", reference ? "on" : "off");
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
  if (info->channel >= kChannels) {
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
  if (!LinkFramesAllowed(frames)) {
    char text[124];
    snprintf(text, sizeof text, "Buffer size %ld isn't supported: pick %d to %d in steps of %d.", frames, kSharedBlock,
             kMaxFrames, kSharedBlock);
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
  if (!engine_.Open(frames, rate_, SavedSpdif(), this, &error_)) {
    disposeBuffers();
    return ASE_HWMalfunction;
  }
  error_.clear();
  Log("createBuffers: %ld channels, %ld frames (%.2f ms) at %d Hz, %s; latencies in %d, out %d frames", count, frames,
      frames * 1000.0 / rate_, rate_, time_info_ ? "time info" : "plain bufferSwitch", engine_.input_latency(frames),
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

// A menu, as that needs nothing from the host: what is going on, and the buffer sizes to pick from.
ASIOError Driver::controlPanel() {
  constexpr long kSizes[] = {64, 128, 192, 256, 384, 512, 1024, 2048};
  static_assert(LinkFramesAllowed(kSizes[0]) && LinkFramesAllowed(kSizes[4]));
  const long current = callbacks_ ? frames_ : PreferredFrames();
  const HMENU menu = CreatePopupMenu();
  if (!menu) return ASE_NoMemory;
  AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Buffer size, with the delay from input to output (estimated):");
  for (const long size : kSizes) {
    wchar_t text[80];
    swprintf_s(text, L"%ld samples\t%.1f ms", size, (engine_.input_latency(size) + engine_.output_latency(size)) * 1000.0 / rate_);
    AppendMenuW(menu, MF_STRING | (size == current ? MF_CHECKED : 0), static_cast<UINT_PTR>(size), text);
  }
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  constexpr UINT_PTR kSpdifItem = 1;
  const bool spdif = SavedSpdif();
  AppendMenuW(menu, MF_STRING | (spdif ? MF_CHECKED : 0), kSpdifItem, L"S/PDIF input (inputs 3 and 4), for all programs. The Mbox 2 then follows that device's clock");
  if (callbacks_) {
    wchar_t text[160];
    const StreamStats s = engine_.stats();
    if (spdif && s.measured_rate) {
      const bool right = std::abs(s.measured_rate - rate_) < rate_ / 100;
      swprintf_s(text, L"S/PDIF: running at %.1f kHz%s", s.measured_rate / 1000.0, right ? L"" : L". Set the same sample rate here and on the S/PDIF device");
      AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, text);
    }
    swprintf_s(text, L"Dropouts since start: %llu (the music program was too late), %llu (USB)", s.input_waits, s.late_periods - s.input_waits + s.capture_gaps);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, text);
  }
  AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, rate_ == kRate ? L"48 kHz, 24-bit" : L"44.1 kHz, 24-bit");
  // Menus need an owner on this thread; the host's window may not be, or be missing.
  const HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", kRegistryName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
  POINT at{};
  GetCursorPos(&at);
  SetForegroundWindow(owner);
  const long picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, 0, owner, nullptr);
  DestroyMenu(menu);
  DestroyWindow(owner);
  if (window_) SetForegroundWindow(window_);
  if (picked == static_cast<long>(kSpdifItem)) return setClockSource(spdif ? 0 : 1);
  if (!picked || picked == current) return ASE_OK;
  const DWORD value = static_cast<DWORD>(picked);
  if (RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"BufferFrames", REG_DWORD, &value, sizeof value) != ERROR_SUCCESS) return ASE_HWMalfunction;
  Log("buffer size set to %ld", picked);
  if (callbacks_) Tell(kAsioResetRequest);  // the host then asks for the size again
  return ASE_OK;
}

ASIOError Driver::future(long selector, void* opt) {
  switch (selector) {
    case kAsioCanTimeInfo:
      return ASE_SUCCESS;
    case kFutureGetStats:
      if (!opt) return ASE_InvalidParameter;
      *static_cast<StreamStats*>(opt) = engine_.stats();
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
    time.timeInfo.sampleRate = rate_;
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
  error_ = "The Mbox was disconnected, or another program changed its settings. Reset the driver in your DAW's audio settings.";
  Log("device lost; asking the host for a reset");
  Tell(kAsioResetRequest);
}

}  // namespace mbox2::asio
