// Test recorder for the virtual Mbox 2 on Windows, through WASAPI.
//   winrec count SEC    exclusive mode, 24-bit: checks the count of mbox2usb --loopback, frame by frame
//   winrec level SEC    shared mode: peak and rms of both inputs
// Then `spdif` for the S/PDIF input, and 44100 to count at that rate.
#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>  // after mmdeviceapi.h
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

using Microsoft::WRL::ComPtr;
#define CHECK(call) do { const HRESULT check_ = (call); if (FAILED(check_)) { std::printf("FAIL  %s: %08lX\n", #call, check_); return 1; } } while (0)

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  const bool count_mode = !std::strcmp(argv[1], "count"), spdif = argc > 3 && !std::strcmp(argv[3], "spdif");
  const DWORD exact_rate = !std::strcmp(argv[argc - 1], "44100") ? 44100 : 48000;
  CHECK(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  ComPtr<IMMDeviceEnumerator> all;
  ComPtr<IMMDeviceCollection> list;
  ComPtr<IMMDevice> device;
  CHECK(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)));
  CHECK(all->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &list));
  UINT devices = 0;
  CHECK(list->GetCount(&devices));
  for (UINT i = 0; i < devices && !device; ++i) {
    ComPtr<IMMDevice> d;
    ComPtr<IPropertyStore> store;
    PROPVARIANT name;
    PropVariantInit(&name);
    if (FAILED(list->Item(i, &d)) || FAILED(d->OpenPropertyStore(STGM_READ, &store)) || FAILED(store->GetValue(PKEY_Device_FriendlyName, &name))) continue;
    if (name.vt == VT_LPWSTR && std::wcsstr(name.pwszVal, L"Mbox 2)") && !std::wcsncmp(name.pwszVal, L"Line", 4) == !spdif) {
      device = d;
      std::printf("recording from: %ls\n", name.pwszVal);
    }
    PropVariantClear(&name);
  }
  if (!device) {
    std::printf("FAIL  no recording device named Mbox 2\n");
    return 1;
  }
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
  CHECK(client->Initialize(count_mode ? AUDCLNT_SHAREMODE_EXCLUSIVE : AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, count_mode ? period : 0,
                           count_mode ? period : 0, count_mode ? &exact.Format : mix, nullptr));
  UINT32 size = 0;
  CHECK(client->GetBufferSize(&size));
  std::printf("%s mode, mix %lu Hz %u ch, device period %.2f ms, buffer %u frames\n", count_mode ? "exclusive" : "shared", mix->nSamplesPerSec, mix->nChannels, period / 1e4, size);
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  CHECK(client->SetEventHandle(event));
  ComPtr<IAudioCaptureClient> capture;
  CHECK(client->GetService(IID_PPV_ARGS(&capture)));
  DWORD task = 0;
  AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  const int rate = count_mode ? static_cast<int>(exact_rate) : static_cast<int>(mix->nSamplesPerSec);
  const int64_t total = static_cast<int64_t>(std::atof(argv[2]) * rate);
  int64_t at = 0, wrong = 0;
  int breaks = 0;
  uint32_t expected = 0;
  double peak[2] = {}, squares[2] = {};
  CHECK(client->Start());
  while (at < total) {
    if (WaitForSingleObject(event, 2000) != WAIT_OBJECT_0) {
      std::printf("FAIL  no audio arrived any more after %.2f s\n", static_cast<double>(at) / rate);
      return 1;
    }
    UINT32 waiting = 0;
    CHECK(capture->GetNextPacketSize(&waiting));
    while (waiting) {
      BYTE* data = nullptr;
      UINT32 frames = 0;
      DWORD flags = 0;
      const HRESULT r = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
      if (r == AUDCLNT_S_BUFFER_EMPTY) break;
      CHECK(r);
      if (at && (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)) ++breaks;
      for (UINT32 i = 0; i < frames; ++i, ++at) {
        if (count_mode) {
          const BYTE *p = data + i * 6 + (spdif ? 3 : 0), *q = data + i * 6 + (spdif ? 0 : 3);
          const uint32_t v = p[0] | p[1] << 8 | p[2] << 16, w = q[0] | q[1] << 8 | q[2] << 16;
          if (w != (~v & 0xFFFFFF) || (at && v != expected)) {
            if (!wrong++) std::printf("first difference at frame %lld: %06X %06X, expected %06X\n", static_cast<long long>(at), v, w, expected);
          }
          expected = (v + 1) & 0xFFFFFF;
        } else if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
          for (int c = 0; c < std::min<int>(2, mix->nChannels); ++c) {
            const double v = reinterpret_cast<const float*>(data)[i * mix->nChannels + c];  // the mix format is float
            peak[c] = std::max(peak[c], std::fabs(v));
            squares[c] += v * v;
          }
        }
      }
      CHECK(capture->ReleaseBuffer(frames));
      if (count_mode) break;  // one buffer per event in exclusive mode
      CHECK(capture->GetNextPacketSize(&waiting));
    }
  }
  client->Stop();
  const auto db = [](double v) { return 20 * std::log10(std::max(v, 1e-9)); };
  if (count_mode) {
    std::printf("%s  %lld frames, %lld not in order, Windows reported %d breaks\n", wrong || breaks ? "FAIL" : "ok  ", static_cast<long long>(at), static_cast<long long>(wrong), breaks);
  } else {
    std::printf("%s  %lld frames, Windows reported %d breaks\n", breaks ? "FAIL" : "ok  ", static_cast<long long>(at), breaks);
    for (int c = 0; c < std::min<int>(2, mix->nChannels); ++c)
      std::printf("      input %d: peak %.1f dBFS, rms %.1f dBFS\n", c + 1, db(peak[c]), db(std::sqrt(squares[c] / static_cast<double>(at))));
  }
  return wrong || breaks;
}
