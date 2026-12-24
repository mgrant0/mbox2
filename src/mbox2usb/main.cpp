// mbox2usb: shows a full-size Mbox 2 (Avid firmware) to the computer as a standard USB device with playback, recording and MIDI.
//   mbox2usb --auto        connects by itself, also after unplugging or sleep (auto.h); mbox2usb --stop ends that
//   mbox2usb --repair      starts the Mbox 2's USB driver if Windows failed to (auto.h); needs administrator rights
//   mbox2usb --set-up-socket   gives the Mbox 2 its USB driver in the socket it is in now (auto.h); needs administrator rights
//   mbox2usb --driver-status | --virtual-present    for the installer (auto.h)
//   mbox2usb [--port 3241] [--stats] [--high-speed] [--loopback [--record FILE] [--ppm N]]
// --loopback leaves the Mbox 2 alone, to test the USB side: MIDI goes straight back, and playback is taken by a clock that
// is N parts per million fast and written to FILE (raw, stereo, 24-bit little-endian). The computer records a count
// from that clock: up on the left, its complement on the right, and the other way round from S/PDIF.
// The ASIO driver gets at the Mbox 2 through this program too (share.h), so everything works at the same time.
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "device.h"
#include "server.h"
#ifdef _WIN32
#include "auto.h"
#include "bridge.h"
#include <timeapi.h>
#endif

namespace {
std::atomic<bool> g_stop{false};
void OnSignal(int) { g_stop = true; }
void Print(const std::string& line) {
  std::printf("%s\n", line.c_str());
  std::fflush(stdout);
}

// Stands in for the Mbox 2's clock: 1 ms of audio at a time.
void FakeClock(mbox2usb::Server* server, std::FILE* file, double ppm) {
  using namespace std::chrono;
  using mbox2usb::Server;
  uint8_t block[mbox2usb::kAudioPacket];
  uint32_t counts[Server::kInputCount] = {};
  mbox2usb::Milliseconds inputs[Server::kInputCount], play;
  const auto start = steady_clock::now();
  for (int64_t n = 1; !g_stop; ++n) {
    std::this_thread::sleep_until(start + duration_cast<steady_clock::duration>(duration<double>(static_cast<double>(n) / 1000 / (1 + ppm / 1e6))));
    for (const auto input : {Server::kLine, Server::kSpdif}) {
      const int frames = inputs[input].Next(server->record_rate(input));
      for (int i = 0; i < frames; ++i, ++counts[input]) {
        const uint32_t left = input == Server::kLine ? counts[input] : ~counts[input];
        for (int b = 0; b < 3; ++b) block[i * 6 + b] = static_cast<uint8_t>(left >> 8 * b), block[i * 6 + 3 + b] = static_cast<uint8_t>(~left >> 8 * b);
      }
      server->Push(input, block, frames);
    }
    const int frames = play.Next(server->play_rate());
    server->Pull(block, frames);
    if (file) std::fwrite(block, mbox2usb::kFrameBytes, static_cast<size_t>(frames), file);
  }
}
}  // namespace

int main(int argc, char** argv) {
  int port = 3241;  // 3240, the usual one, is usbipd-win's
  bool loopback = false, show = false, high_speed = false;
  const char* record = nullptr;
  double ppm = 0;
  bool driver_status = false, virtual_present = false;
  bool automatic = false, stop = false, repair = false, socket = false;
  int drop = 0;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--loopback")) loopback = true;
    else if (!std::strcmp(argv[i], "--stats")) show = true;
    else if (!std::strcmp(argv[i], "--high-speed")) high_speed = true;
    else if (!std::strcmp(argv[i], "--auto")) automatic = true;
    else if (!std::strcmp(argv[i], "--stop")) stop = true;
    else if (!std::strcmp(argv[i], "--repair")) repair = true;
    else if (!std::strcmp(argv[i], "--set-up-socket")) socket = true;
    else if (!std::strcmp(argv[i], "--driver-status")) driver_status = true;
    else if (!std::strcmp(argv[i], "--virtual-present")) virtual_present = true;
    else if (!std::strcmp(argv[i], "--drop") && i + 1 < argc) drop = std::atoi(argv[++i]);  // auto.h, for tests
    else if (!std::strcmp(argv[i], "--port") && i + 1 < argc) port = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--record") && i + 1 < argc) record = argv[++i];
    else if (!std::strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = std::atof(argv[++i]);
    else port = 0;
  }
  if (port < 1 || port > 65535) {
    std::printf("usage: mbox2usb --auto | --stop | --repair | --set-up-socket\n       mbox2usb [--port 3241] [--stats] [--high-speed] [--loopback [--record FILE] [--ppm N]]\n");
    return 2;
  }
  std::signal(SIGINT, OnSignal);
  std::signal(SIGTERM, OnSignal);
#ifdef _WIN32
  std::signal(SIGBREAK, OnSignal);
  timeBeginPeriod(1);
  if (stop) return mbox2usb::StopAuto();
  if (repair) return mbox2usb::RepairDriver();
  if (socket) return mbox2usb::SetUpSocket();
  if (driver_status) return mbox2usb::DriverStatus();
  if (virtual_present) return mbox2usb::VirtualPresent();
  if (automatic) return mbox2usb::RunAuto({port, loopback, drop});
#else
  if (stop || automatic || repair || socket || drop || driver_status || virtual_present) return 2;  // Windows only
#endif

  mbox2usb::Server server;
  server.set_high_speed(high_speed);
  std::string error;
  mbox2usb::Server::OnOut on_out = [&server](const uint8_t* packets, size_t size) {
    server.Send(packets, size);
    return true;
  };
#ifdef _WIN32
  mbox2usb::Bridge bridge(&server);
  if (!loopback) {
    if (!bridge.Start(&error)) {
      Print(error);
      return 1;
    }
    on_out = [&bridge](const uint8_t* packets, size_t size) { return bridge.ToMbox(packets, size); };
  }
#else
  if (!loopback) {
    Print("Only --loopback works on this system: Linux has its own driver for the Mbox 2.");
    return 2;
  }
#endif
  if (!server.Start(static_cast<uint16_t>(port), on_out, Print, &error)) {
    Print(error);
    return 1;
  }
  std::FILE* file = loopback && record ? std::fopen(record, "wb") : nullptr;
  std::thread clock;
  if (loopback) clock = std::thread([&] { FakeClock(&server, file, ppm); });
  Print("ready on 127.0.0.1:" + std::to_string(port) + (loopback ? ", loopback" : ""));
  bool playing = false, recording = false;
  uint64_t frames = 0, recorded = 0;
  for (int tick = 0; !g_stop; ++tick) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
#ifdef _WIN32
    if (!loopback && !bridge.running()) {
      Print("The Mbox 2 is gone.");
      break;
    }
#endif
    if (tick % 10) continue;
    const auto s = server.play_stats();
    if (s.playing != playing || (show && s.playing)) {
      std::string line = std::string(s.playing ? "playing" : "stopped") + ": " + std::to_string(s.frames - frames) + " frames, " +
                         std::to_string(s.gaps) + " gaps so far";
      if (s.playing) line += ", at least " + std::to_string(s.fewest) + " waiting";
#ifdef _WIN32
      if (!loopback) line += "; Mbox 2: ran dry " + std::to_string(bridge.stats().late_periods) + ", input lost " + std::to_string(bridge.stats().capture_gaps);
#endif
      Print(line);
    }
    playing = s.playing;
    frames = s.frames;
    const auto r = server.record_stats(mbox2usb::Server::kLine);
    if (r.recording != recording || (show && r.recording))
      Print(std::string(r.recording ? "recording" : "recording stopped") + ": " + std::to_string(r.frames - recorded) + " frames, " + std::to_string(r.gaps) + " gaps so far");
    recording = r.recording;
    recorded = r.frames;
  }
  g_stop = true;
  if (clock.joinable()) clock.join();
  if (file) std::fclose(file);
  server.Stop();  // before the bridge it calls
  return 0;
}
