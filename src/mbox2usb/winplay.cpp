// Test player for the virtual Mbox 2 on Windows, through WASAPI.
//   winplay pattern SEC [44100]    exclusive mode, 24-bit: a counting pattern (loud noise: only for mbox2usb --loopback)
//   winplay silence SEC [44100]    exclusive mode, 24-bit
//   winplay tone SEC [DB]  shared mode: a quiet 440 Hz tone, -36 dBFS or DB (at most -20)
// Both print how evenly Windows took the audio.
#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>  // after mmdeviceapi.h
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>

using Microsoft::WRL::ComPtr;
#define CHECK(call) do { const HRESULT check_ = (call); if (FAILED(check_)) { std::printf("FAIL  %s: %08lX\n", #call, check_); return 1; } } while (0)

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const bool silence = !std::strcmp(argv[1], "silence"), pattern = silence || !std::strcmp(argv[1], "pattern");
  const DWORD exact_rate = !std::strcmp(argv[argc - 1], "44100") ? 44100 : 48000;
  CHECK(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  ComPtr<IMMDeviceEnumerator> all;
  ComPtr<IMMDeviceCollection> list;
  ComPtr<IMMDevice> device;
  CHECK(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)));
  CHECK(all->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list));
  UINT count = 0;
  CHECK(list->GetCount(&count));
  for (UINT i = 0; i < count && !device; ++i) {
    ComPtr<IMMDevice> d;
    ComPtr<IPropertyStore> store;
    PROPVARIANT name;
    PropVariantInit(&name);
    if (FAILED(list->Item(i, &d)) || FAILED(d->OpenPropertyStore(STGM_READ, &store)) || FAILED(store->GetValue(PKEY_Device_FriendlyName, &name))) continue;
    if (name.vt == VT_LPWSTR && std::wcsstr(name.pwszVal, L"Mbox 2)")) {
      device = d;
      std::printf("playing to: %ls\n", name.pwszVal);
    }
    PropVariantClear(&name);
  }
  if (!device) {
    std::printf("FAIL  no playback device named Mbox 2\n");
    return 1;
  }
  ComPtr<IAudioEndpointVolume> volume;
  float volume_db = 0;
  BOOL muted = FALSE;
  CHECK(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &volume));
  CHECK(volume->GetMasterVolumeLevel(&volume_db));
  CHECK(volume->GetMute(&muted));
  const double level = argc > 3 ? std::min(std::atof(argv[3]), -20.0) : -36.0, amplitude = std::pow(10.0, level / 20);
  std::printf("volume in Windows %.1f dB%s\n", volume_db, muted ? ", MUTED" : "");
  ComPtr<IAudioClient> client;
  CHECK(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client));
  REFERENCE_TIME period = 0, shortest = 0;
  CHECK(client->GetDevicePeriod(&period, &shortest));
  WAVEFORMATEXTENSIBLE exact{};
  exact.Format = {WAVE_FORMAT_EXTENSIBLE, 2, exact_rate, exact_rate * 6, 6, 24, 22};
  exact.Samples.wValidBitsPerSample = 24;
  exact.dwChannelMask = 3;
  exact.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
  WAVEFORMATEX* mix = nullptr;
  CHECK(client->GetMixFormat(&mix));
  if (pattern) {
    HRESULT r = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period, &exact.Format, nullptr);
    if (r == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
      UINT32 aligned = 0;
      CHECK(client->GetBufferSize(&aligned));
      period = static_cast<REFERENCE_TIME>(1e7 * aligned / exact_rate + 0.5);
      client.Reset();
      CHECK(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client));
      r = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period, &exact.Format, nullptr);
    }
    CHECK(r);
  } else {
    CHECK(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, mix, nullptr));
  }
  UINT32 size = 0;
  REFERENCE_TIME latency = 0;
  CHECK(client->GetBufferSize(&size));
  CHECK(client->GetStreamLatency(&latency));
  std::printf("%s mode, mix %lu Hz %u ch, device period %.2f ms (shortest %.2f), buffer %u frames, stream latency %.2f ms\n", pattern ? "exclusive" : "shared",
              mix->nSamplesPerSec, mix->nChannels, period / 1e4, shortest / 1e4, size, latency / 1e4);
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  CHECK(client->SetEventHandle(event));
  ComPtr<IAudioRenderClient> render;
  ComPtr<IAudioClock> clock;
  CHECK(client->GetService(IID_PPV_ARGS(&render)));
  CHECK(client->GetService(IID_PPV_ARGS(&clock)));
  DWORD task = 0;
  AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  const int rate = pattern ? static_cast<int>(exact_rate) : static_cast<int>(mix->nSamplesPerSec);
  const int64_t length = static_cast<int64_t>(std::atof(argv[2]) * rate), total = length + rate / 10;
  int64_t at = 0;
  auto fill = [&](UINT32 frames) -> HRESULT {
    BYTE* data = nullptr;
    const HRESULT r = render->GetBuffer(frames, &data);
    if (FAILED(r)) return r;
    for (UINT32 i = 0; i < frames; ++i, ++at) {
      if (pattern) {
        const uint32_t v = at < length && !silence ? static_cast<uint32_t>(at + 1) : 0, w = at < length && !silence ? ~v : 0;
        for (int b = 0; b < 3; ++b) data[i * 6 + b] = static_cast<BYTE>(v >> 8 * b), data[i * 6 + 3 + b] = static_cast<BYTE>(w >> 8 * b);
      } else {
        const double edge = std::clamp(std::min(at, length - at) / (rate * 0.05), 0.0, 1.0);
        const float v = static_cast<float>(amplitude * edge * std::sin(6.283185307179586 * 440 * static_cast<double>(at) / rate));
        for (int c = 0; c < mix->nChannels; ++c) reinterpret_cast<float*>(data)[i * mix->nChannels + c] = c < 2 ? v : 0;  // the mix format is float
      }
    }
    return render->ReleaseBuffer(frames, 0);
  };
  CHECK(fill(size));
  LARGE_INTEGER frequency, now, last{};
  QueryPerformanceFrequency(&frequency);
  UINT64 clock_rate = 0, position = 0, stamp = 0, first_position = 0, first_stamp = 0;
  CHECK(clock->GetFrequency(&clock_rate));
  CHECK(client->Start());
  double longest = 0;
  int events = 0, late = 0;
  std::string when;  // to compare with driver.log
  while (at < total) {
    if (WaitForSingleObject(event, 2000) != WAIT_OBJECT_0) {
      std::printf("FAIL  Windows stopped asking for audio after %.2f s\n", static_cast<double>(at) / rate);
      return 1;
    }
    QueryPerformanceCounter(&now);
    if (last.QuadPart && events > 20) {
      const double gap = 1000.0 * static_cast<double>(now.QuadPart - last.QuadPart) / static_cast<double>(frequency.QuadPart);
      longest = std::max(longest, gap);
      if (gap > 1.5 * period / 1e4) {
        ++late;
        SYSTEMTIME t;
        GetLocalTime(&t);
        char text[40];
        std::snprintf(text, sizeof text, " %02d:%02d:%02d.%03d %.0f ms", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, gap);
        if (late <= 5) when += text;
      }
    }
    last = now;
    UINT32 waiting = 0;
    if (!pattern) CHECK(client->GetCurrentPadding(&waiting));
    if (size > waiting) CHECK(fill(size - waiting));
    if (++events == 100) CHECK(clock->GetPosition(&first_position, &first_stamp));
  }
  CHECK(clock->GetPosition(&position, &stamp));
  Sleep(static_cast<DWORD>(2 * 1000.0 * size / rate) + 20);
  client->Stop();
  std::printf("%d turns, longest wait %.2f ms, %d over 1.5 periods", events, longest, late);
  if (first_stamp && stamp > first_stamp)
    std::printf("; Windows sees the device run at %.1f Hz", static_cast<double>(position - first_position) / static_cast<double>(clock_rate) * rate / (static_cast<double>(stamp - first_stamp) / 1e7));
  if (late) std::printf("; late at%s", when.c_str());
  std::printf("\n");
  return 0;
}
