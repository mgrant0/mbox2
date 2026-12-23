// mbox2probe: first audio test of a full-size Digidesign Mbox 2 (0DBA:3000) on Avid's own firmware, from Windows.
// It starts the device the way Linux does (snd_usb_mbox2_boot_quirk in sound/usb/quirks.c), plays a quiet tone and
// records the inputs to WAV files. It writes nothing to the device's firmware. See docs/mbox2-full/HANDOFF.md.
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

#include "audio.h"
#include "midi.h"
#include "startup.h"
#include "usb.h"

namespace {

using namespace probe;

constexpr uint16_t kAudioPacket = 296, kFeedbackPacket = 3;
constexpr int kQueue = 6;  // transfers of 8 ms in flight per endpoint
constexpr double kLoudest = -12;

std::atomic<bool> g_stop{false};

BOOL WINAPI OnCtrl(DWORD) {
  g_stop = true;
  return TRUE;
}

struct Options {
  std::vector<int> outs, ins;
  double seconds = 5, hz = 440, level = -40;
  bool left = true, right = true;
  int out_alt = 2, in_alt = 2;
  std::map<int, int> alts;                    // interface -> alternate, over out_alt and in_alt
  std::vector<std::pair<int, int>> rates;     // endpoint, Hz: sent in order once the alternates are selected
  bool order_test = false;
  bool send = false;
  int start_rate = 48000;
  std::string folder = ".";
};

const char* kUsage =
    "mbox2probe <command> [options]     (full-size Mbox 2 on Avid's firmware)\n"
    "\n"
    "  info       which driver Windows has on the Mbox 2; doesn't talk to it\n"
    "  start      startup sequence only, no audio\n"
    "  tone       play a quiet tone          (default: interface 2)\n"
    "  record     record both input pairs    (interfaces 4 and 5) to WAV files\n"
    "  both       tone and record at the same time\n"
    "  order      playback byte order by ear: low tone = big-endian, high tone = little-endian\n"
    "  midi       show what arrives at MIDI in; with --send 1, also send test messages to MIDI out\n"
    "  selftest   check this program's own maths; needs no device\n"
    "\n"
    "  --out 2|3|2,3        playback interface(s)\n"
    "  --in 4|5|4,5         recording interface(s)\n"
    "  --channel left|right|both\n"
    "  --level -40          tone level in dBFS, at most -12\n"
    "  --hz 440  --seconds 5\n"
    "  --out-alt 2|3  --in-alt 2|3    alternate settings to try\n"
    "  --alts 42,53         alternate per interface: 4 on alternate 2, 5 on alternate 3\n"
    "  --rates 86:0,03:48000    sample-rate requests after selecting (Hz 0: follow S/PDIF, on the first Mbox)\n"
    "  --start-rate 44100   sample rate in the startup sequence, before selecting\n"
    "  --folder PATH        where the WAV files go\n";

bool Info() {
  const DeviceState state = FindDevice();
  if (!state.present) {
    std::printf("Mbox 2: not found on USB (looking for 0DBA:3000).\n");
    return false;
  }
  std::printf("Mbox 2: %s\ndriver: %s", state.instance.c_str(), state.service.empty() ? "none" : state.service.c_str());
  if (state.problem) std::printf(", not running (Device Manager code %lu)", state.problem);
  std::printf("\n");
  if (_stricmp(state.service.c_str(), "VBoxUSB") == 0 && !state.problem) {
    std::printf("Ready for the start, tone and record commands.\n");
    return true;
  }
  std::printf(
      "\nThis program needs usbipd's driver on it. In a terminal opened as administrator:\n"
      "  usbipd bind --force --hardware-id 0dba:3000\n"
      "To put the previous driver back:\n"
      "  usbipd unbind --hardware-id 0dba:3000\n");
  return false;
}

bool Start(Device* device, int hz) {
  std::string error;
  if (StartMbox2(device, [](const std::string& line) { std::printf("%s\n", line.c_str()); }, &error, hz)) return true;
  std::printf("%s\n", error.c_str());
  return false;
}

struct Stream {
  int interface_number = 0;
  uint8_t address = 0;
  bool is_feedback = false;
  Stream* feeds = nullptr;  // feedback: the playback stream it paces
  // playback
  std::unique_ptr<Tone> tone;
  int64_t order_position = 0;
  Pacer pacer;
  // recording
  std::vector<uint8_t> raw;
  // statistics
  int64_t packets = 0, bad = 0, empty = 0, replies = 0, invalid = 0;
  double low = 1e9, high = 0;
  bool feedback_big_endian = false;
  std::vector<uint8_t> last_feedback;
  std::map<int, int64_t> sizes;
};

class Session {
 public:
  Session(Device* device, const Options& options) : device_(device), options_(options) {}

  bool Run() {
    for (int number : options_.outs) {
      if (!Select(number, options_.out_alt)) return Finish(false);
      Stream* out = Add(number, static_cast<uint8_t>(number + 1));
      out->tone = std::make_unique<Tone>(options_.hz, options_.level, options_.left, options_.right,
                                         static_cast<int64_t>(options_.seconds * kRate));
      out->pacer.Set(options_.start_rate / 1000.0);
      Stream* feedback = Add(number, static_cast<uint8_t>(0x80 | (number + 1)));
      feedback->is_feedback = true;
      feedback->feeds = out;
    }
    for (int number : options_.ins) {
      if (!Select(number, options_.in_alt)) return Finish(false);
      Add(number, static_cast<uint8_t>(0x80 | (number + 1)));
    }
    for (const auto& rate : options_.rates) SetRate(rate.first, rate.second);
    for (auto& stream : streams_) ShowRate(*stream);
    // Round robin, so the streams start within a millisecond or so of each other.
    for (int i = 0; i < kQueue; ++i) {
      for (auto& stream : streams_) {
        transfers_.push_back(std::make_unique<IsoTransfer>());
        transfers_.back()->address = stream->address;
        if (!Submit(stream.get(), transfers_.back().get())) return Finish(false);
      }
    }
    std::printf("running for %.1f s (Ctrl+C stops)...\n", options_.seconds);
    std::fflush(stdout);
    const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(options_.seconds * 1000) + 100;
    while (!g_stop && GetTickCount64() < end) {
      if (!Pump(1000, true)) return Finish(false);
    }
    return Finish(true);
  }

  void Report() {
    std::printf("\n");
    for (auto& stream : streams_) {
      Stream& s = *stream;
      std::printf("interface %d endpoint %02X: %lld packets, %lld with errors", s.interface_number, s.address,
                  static_cast<long long>(s.packets), static_cast<long long>(s.bad));
      if (s.is_feedback) {
        std::printf(", %lld feedback values", static_cast<long long>(s.replies));
        if (s.replies) std::printf(" of %.4f to %.4f frames/ms", s.low, s.high);
        if (s.feedback_big_endian) std::printf(" (big-endian)");
        if (s.invalid) std::printf(", %lld not understood", static_cast<long long>(s.invalid));
        if (!s.last_feedback.empty()) std::printf(", last bytes %s", Hex(s.last_feedback).c_str());
        std::printf("\n");
      } else if (s.tone) {
        std::printf(", sent at %.4f frames/ms\n", s.pacer.rate());
      } else {
        if (s.packets > s.empty) std::printf(", %.3f frames/ms", static_cast<double>(s.raw.size()) / kFrameBytes / static_cast<double>(s.packets - s.empty));
        std::printf(", %lld empty, sizes", static_cast<long long>(s.empty));
        for (auto& size : s.sizes) std::printf(" %dx%lld", size.first, static_cast<long long>(size.second));
        std::printf("\n");
        ReportRecording(s);
      }
    }
  }

 private:
  Stream* Add(int number, uint8_t address) {
    streams_.push_back(std::make_unique<Stream>());
    streams_.back()->interface_number = number;
    streams_.back()->address = address;
    return streams_.back().get();
  }

  void SetRate(int endpoint, int hz) {
    std::vector<uint8_t> rate = {static_cast<uint8_t>(hz), static_cast<uint8_t>(hz >> 8), static_cast<uint8_t>(hz >> 16)};
    std::string error;
    const bool ok = device_->Control(0x22, 0x01, 0x0100, static_cast<uint16_t>(endpoint), &rate, &error);
    std::printf("set endpoint %02X to %d Hz: %s\n", endpoint, hz, ok ? "accepted" : error.c_str());
  }

  bool Select(int number, int alternate) {
    const auto chosen = options_.alts.find(number);
    if (chosen != options_.alts.end()) alternate = chosen->second;
    std::string error;
    if (!device_->SelectAlternate(static_cast<uint8_t>(number), static_cast<uint8_t>(alternate), &error)) {
      std::printf("interface %d alternate %d: %s\n", number, alternate, error.c_str());
      return false;
    }
    selected_.push_back(number);
    return true;
  }

  void ShowRate(const Stream& stream) {
    if (stream.is_feedback) return;
    std::string error;
    std::vector<uint8_t> rate(3);
    if (device_->Control(0xA2, 0x81, 0x0100, stream.address, &rate, &error) && rate.size() == 3) {
      std::printf("endpoint %02X reports %d Hz\n", stream.address, rate[0] | rate[1] << 8 | rate[2] << 16);
    } else {
      std::printf("endpoint %02X doesn't report its rate (%s)\n", stream.address,
                  error.empty() ? "short reply" : error.c_str());
    }
  }

  bool Submit(Stream* stream, IsoTransfer* transfer) {
    std::string error;
    bool ok;
    if (stream->tone) {
      transfer->data.resize(size_t{kAudioPacket} * kIsoPackets);
      transfer->urb = Urb{};
      uint32_t offset = 0;
      for (int i = 0; i < kIsoPackets; ++i) {
        const int frames = stream->pacer.Next();
        if (options_.order_test) {
          WriteOrderTest(&transfer->data[offset], frames, &stream->order_position,
                         static_cast<int64_t>(options_.seconds * kRate));
        } else {
          stream->tone->Write(&transfer->data[offset], frames);
        }
        transfer->urb.packets[i].offset = static_cast<uint16_t>(offset);
        transfer->urb.packets[i].length = static_cast<uint16_t>(frames * kFrameBytes);
        offset += static_cast<uint32_t>(frames * kFrameBytes);
      }
      ok = device_->SubmitOut(transfer, offset, kIsoPackets, &error);
    } else {
      ok = device_->SubmitIn(transfer, stream->is_feedback ? kFeedbackPacket : kAudioPacket, kIsoPackets, &error);
    }
    if (ok) {
      ++in_flight_;
    } else {
      std::printf("endpoint %02X: transfer not accepted: %s\n", stream->address, error.c_str());
    }
    return ok;
  }

  // Handles one finished transfer; false if nothing finished in time or it can't go on.
  bool Pump(DWORD timeout_ms, bool resubmit) {
    DWORD status = 0;
    IsoTransfer* transfer = device_->Wait(timeout_ms, &status);
    if (!transfer) {
      if (resubmit) std::printf("USB transfers stopped arriving: %s\n", Win32Text(status).c_str());
      return false;
    }
    --in_flight_;
    if (status != ERROR_SUCCESS) {
      if (resubmit) std::printf("endpoint %02X: %s\n", transfer->address, Win32Text(status).c_str());
      return !resubmit;
    }
    Stream* stream = nullptr;
    for (auto& s : streams_) {
      if (s->address == transfer->address) stream = s.get();
    }
    if (resubmit) Collect(stream, *transfer);
    return !resubmit || Submit(stream, transfer);
  }

  void Collect(Stream* s, const IsoTransfer& transfer) {
    for (const IsoPacket& packet : transfer.urb.packets) {
      ++s->packets;
      if (packet.status || transfer.urb.error) {
        ++s->bad;
        // Keep the recording's timing across a lost millisecond.
        if (!s->tone && !s->is_feedback && !s->raw.empty()) s->raw.resize(s->raw.size() + 48 * kFrameBytes);
        continue;
      }
      if (s->tone) continue;
      const size_t length = std::min<size_t>(packet.length, transfer.data.size() - packet.offset);
      const uint8_t* data = transfer.data.data() + packet.offset;
      if (!length) {
        ++s->empty;
      } else if (s->is_feedback) {
        s->last_feedback.assign(data, data + length);
        bool big = false;
        const double rate = length == 3 ? Feedback(data, &big) : 0;
        if (rate == 0) {
          ++s->invalid;
          continue;
        }
        ++s->replies;
        s->feedback_big_endian = big;
        s->low = std::min(s->low, rate);
        s->high = std::max(s->high, rate);
        s->feeds->pacer.Set(rate);
      } else {
        ++s->sizes[static_cast<int>(length)];
        s->raw.insert(s->raw.end(), data, data + length - length % kFrameBytes);
      }
    }
  }

  // Stops everything and returns ok. Buffers are only freed once the driver has let go of them.
  bool Finish(bool ok) {
    std::string error;
    const ULONGLONG limit = GetTickCount64() + 1000;
    while (in_flight_ > 0 && GetTickCount64() < limit && Pump(200, false)) {
    }
    if (in_flight_ > 0) {
      for (auto& stream : streams_) device_->Abort(stream->address, &error);
      while (in_flight_ > 0 && Pump(1000, false)) {
      }
    }
    if (in_flight_ > 0) {
      std::printf("%d transfers never finished; replug the Mbox 2 before the next try.\n", in_flight_);
      for (auto& transfer : transfers_) transfer.release();
    }
    for (int number : selected_) device_->SelectAlternate(static_cast<uint8_t>(number), 0, &error);
    return ok;
  }

  void ReportRecording(const Stream& s) {
    if (s.raw.empty()) {
      std::printf("  nothing recorded\n");
      return;
    }
    const Order order = GuessOrder(s.raw);
    const bool big = order != Order::kLittle;
    const char* names[] = {"digital silence, byte order unknown", "big-endian", "little-endian",
                           "unclear, big-endian assumed"};
    std::printf("  %.2f s, samples: %s\n", static_cast<double>(s.raw.size()) / kFrameBytes / kRate,
                names[static_cast<int>(order)]);
    for (int channel = 0; channel < 2; ++channel) {
      const Levels l = Measure(s.raw, channel, big, options_.hz);
      std::printf("  %s  peak %7.1f  rms %7.1f dBFS", channel ? "right" : "left ", l.peak, l.rms);
      if (!options_.outs.empty()) std::printf("  %.0f Hz tone %7.1f", options_.hz, l.tone);
      std::printf("\n");
    }
    const std::string path = options_.folder + "\\mbox2-if" + std::to_string(s.interface_number) + ".wav";
    std::printf(WriteWav(path, s.raw, big) ? "  saved %s\n" : "  could not write %s\n", path.c_str());
  }

  Device* device_;
  const Options& options_;
  std::vector<std::unique_ptr<Stream>> streams_;
  std::vector<std::unique_ptr<IsoTransfer>> transfers_;
  std::vector<int> selected_;
  int in_flight_ = 0;
};

// MIDI in: prints raw packets and the messages in them. --send: a note, a program change and a system exclusive message
// on MIDI out, four times a second apart; with a cable from MIDI out to MIDI in they come back.
int Midi(Device* device, const Options& options) {
  std::string error;
  const uint8_t note_on[] = {0x9F, 60, 1}, note_off[] = {0x8F, 60, 0}, program[] = {0xCF, 5}, clock[] = {0xF8};
  const uint8_t sysex[] = {0xF0, 0x7D, 1, 2, 3, 4, 5, 6, 7, 0xF7};  // 7D: the non-commercial manufacturer id
  std::vector<uint8_t> test;
  PackMidi(note_on, sizeof note_on, &test);
  PackMidi(note_off, sizeof note_off, &test);
  PackMidi(program, sizeof program, &test);
  PackMidi(clock, sizeof clock, &test);
  PackMidi(sysex, sizeof sysex, &test);

  std::vector<std::unique_ptr<IsoTransfer>> transfers;
  int in_flight = 0;
  auto read = [&](IsoTransfer* t) {
    const bool ok = device->SubmitPipe(t, t->address == kMidiInEndpoint ? kInterrupt : kBulk, kMidiPacket, &error);
    if (ok) ++in_flight; else std::printf("endpoint %02X: %s\n", t->address, error.c_str());
    return ok;
  };
  for (uint8_t address : {kMidiInEndpoint}) {
    for (int i = 0; i < 4; ++i) {
      transfers.push_back(std::make_unique<IsoTransfer>());
      transfers.back()->address = address;
      if (!read(transfers.back().get())) break;
    }
  }
  std::printf("listening for %.0f s...\n", options.seconds);
  std::fflush(stdout);
  MidiParser parser;
  const ULONGLONG begin = GetTickCount64(), end = begin + static_cast<ULONGLONG>(options.seconds * 1000);
  ULONGLONG next_send = begin + 500;
  int sends = options.send ? 4 : 0, messages = 0;
  size_t sent_bytes = 0;
  bool stopping = false;
  while (in_flight > 0) {
    const ULONGLONG now = GetTickCount64();
    if (!stopping && (g_stop || now >= end)) {
      stopping = true;
      for (uint8_t address : {kMidiInEndpoint, kMidiOutEndpoint}) device->Abort(address, &error);
    }
    if (!stopping && sends && now >= next_send) {
      for (size_t at = 0; at < test.size(); at += kMidiPacket) {
        const size_t size = std::min<size_t>(kMidiPacket, test.size() - at);
        transfers.push_back(std::make_unique<IsoTransfer>());
        IsoTransfer* t = transfers.back().get();
        t->address = kMidiOutEndpoint;
        t->data.assign(test.begin() + static_cast<std::ptrdiff_t>(at), test.begin() + static_cast<std::ptrdiff_t>(at + size));
        if (device->SubmitPipe(t, kBulk, static_cast<uint32_t>(size), &error)) ++in_flight;
        else std::printf("sending: %s\n", error.c_str());
      }
      --sends;
      next_send = now + 1000;
    }
    DWORD status = 0;
    IsoTransfer* t = device->Wait(20, &status);
    if (!t) {
      if (stopping && GetTickCount64() > end + 3000) {
        std::printf("%d transfers never finished; replug the Mbox 2 before the next try.\n", in_flight);
        for (auto& left : transfers) static_cast<void>(left.release());
        return 1;
      }
      continue;
    }
    --in_flight;
    if (stopping) continue;
    const double at = static_cast<double>(GetTickCount64() - begin) / 1000;
    if (status != ERROR_SUCCESS || t->urb.error) {
      std::printf("%7.3f endpoint %02X: error %u, %s\n", at, t->address, t->urb.error, Win32Text(status).c_str());
      continue;
    }
    if (t->address == kMidiOutEndpoint) {
      sent_bytes += static_cast<size_t>(t->urb.length);
      continue;
    }
    const std::vector<uint8_t> packet(t->data.begin(), t->data.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(static_cast<size_t>(t->urb.length), t->data.size())));
    std::printf("%7.3f endpoint %02X: %s\n", at, t->address, Hex(packet).c_str());
    if (t->address == kMidiInEndpoint) {
      std::vector<uint8_t> bytes;
      UnpackMidi(packet.data(), packet.size(), &bytes);
      for (uint8_t b : bytes) {
        parser.Feed(b, [&](const uint8_t* m, size_t n) {
          ++messages;
          std::printf("        message: %s\n", Hex(std::vector<uint8_t>(m, m + n)).c_str());
        });
      }
    }
    std::fflush(stdout);
    if (!read(t)) break;
  }
  std::printf("%d messages received; %zu of %zu bytes accepted by MIDI out\n", messages, sent_bytes,
              options.send ? test.size() * 4 : size_t{0});
  return 0;
}

int SelfTest() {
  int failures = 0;
  auto check = [&](bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
  };
  bool same = true, close = true;
  for (int i = -32767; i <= 32767; ++i) {
    uint8_t p[3];
    PutEitherOrder(i / 32767.0, p);
    same = same && Sample24(p, true) == Sample24(p, false);
    close = close && std::abs(Sample24(p, true) / 8388608.0 - i / 32767.0) < 1e-4;
  }
  check(same, "tone samples read the same in both byte orders");
  check(close, "tone samples keep their value");

  std::vector<uint8_t> tone(kRate * kFrameBytes);
  Tone(440, -40, true, false, kRate).Write(tone.data(), kRate);
  const Levels left = Measure(tone, 0, true, 440), right = Measure(tone, 1, true, 440);
  check(std::abs(left.peak + 40) < 0.2 && std::abs(left.tone + 40) < 0.2, "a -40 dBFS tone measures -40 dBFS");
  check(right.peak < -120, "the other channel stays silent");

  std::vector<uint8_t> order(kRate * kFrameBytes);
  int64_t position = 0;
  WriteOrderTest(order.data(), kRate, &position, kRate);
  const Levels as_big = Measure(order, 0, true, kBigHz), as_little = Measure(order, 0, false, kLittleHz);
  check(as_big.tone > -34 && as_little.tone > -34 && as_big.peak < -32 && as_little.peak < -32,
        "the byte-order test is one quiet tone per order");
  check(Measure(order, 0, true, kLittleHz).tone < -70 && Measure(order, 0, false, kBigHz).tone < -70,
        "the byte-order test's tones don't mix");

  std::vector<uint8_t> big;
  for (int i = 0; i < kRate; ++i) {
    const int32_t v = static_cast<int32_t>(80000 * std::sin(i * 0.05)) + i % 7;
    for (int c = 0; c < 2; ++c) {
      for (int shift : {16, 8, 0}) big.push_back(static_cast<uint8_t>(v >> shift));
    }
  }
  std::vector<uint8_t> little = big;
  for (size_t i = 0; i < little.size(); i += 3) std::swap(little[i], little[i + 2]);
  check(GuessOrder(big) == Order::kBig && GuessOrder(little) == Order::kLittle, "byte order is recognised");
  check(GuessOrder(std::vector<uint8_t>(600)) == Order::kSilent, "digital silence is recognised");

  bool is_big = false;
  const uint8_t f48[3] = {0x00, 0x00, 0x0C}, f_big[3] = {0x0C, 0x01, 0x00}, junk[3] = {1, 2, 3};
  check(Feedback(f48, &is_big) == 48.0 && !is_big, "feedback 48.0 is decoded");
  check(Feedback(f_big, &is_big) > 48.0 && is_big, "big-endian feedback is decoded");
  const uint8_t startup[3] = {0xA0, 0x61, 0x0C};  // 49.525
  check(Feedback(junk, &is_big) == 0 && Feedback(startup, &is_big) == 0, "nonsense feedback is rejected");
  Pacer pacer;
  pacer.Set(48.01);
  int64_t sent = 0;
  for (int i = 0; i < 10000; ++i) sent += pacer.Next();
  check(std::llabs(sent - 480100) <= 1, "packet sizes follow the feedback rate");

  const std::vector<uint8_t> stream = {60, 0x90, 60, 100, 62, 0xF8, 101, 0xC1, 5, 0xF0, 1, 0xF8, 2, 0xF7, 60, 0xF2, 1, 2, 0xF0, 9, 0x80, 1, 2, 0xF6};
  std::vector<uint8_t> groups, back;
  PackMidi(stream.data(), stream.size(), &groups);
  groups.insert(groups.end(), 4, uint8_t{0});
  UnpackMidi(groups.data(), groups.size(), &back);
  check(back == stream && groups[3] == 3, "MIDI bytes survive packing");
  MidiParser parser;
  std::string text;
  for (uint8_t b : back) {
    parser.Feed(b, [&](const uint8_t* m, size_t n) { text += Hex(std::vector<uint8_t>(m, m + n)) + "|"; });
  }
  check(text == "90 3C 64 |F8 |90 3E 65 |C1 05 |F8 |F0 01 02 F7 |F2 01 02 |80 01 02 |F6 |", "MIDI messages are split correctly");
  std::printf(failures ? "%d failed\n" : "all passed\n", failures);
  return failures != 0;
}

bool ParseInterfaces(const std::string& text, int first, std::vector<int>* out) {
  out->clear();
  for (char c : text) {
    if (c == ',') continue;
    const int number = c - '0';
    if (number != first && number != first + 1) return false;
    if (std::find(out->begin(), out->end(), number) == out->end()) out->push_back(number);
  }
  return !out->empty();
}

bool ParseNumber(const std::string& text, double low, double high, double* out) {
  char* end = nullptr;
  *out = std::strtod(text.c_str(), &end);
  return end != text.c_str() && !*end && *out >= low && *out <= high;
}

bool Parse(int argc, char** argv, Options* o) {
  for (int i = 2; i < argc; i += 2) {
    const std::string name = argv[i], value = i + 1 < argc ? argv[i + 1] : "";
    double number = 0;
    bool ok = !value.empty();
    if (name == "--out") {
      ok = ok && ParseInterfaces(value, 2, &o->outs);
    } else if (name == "--in") {
      ok = ok && ParseInterfaces(value, 4, &o->ins);
    } else if (name == "--channel") {
      ok = value == "left" || value == "right" || value == "both";
      o->left = value != "right";
      o->right = value != "left";
    } else if (name == "--level") {
      ok = ParseNumber(value, -90, kLoudest, &o->level);
    } else if (name == "--hz") {
      ok = ParseNumber(value, 20, 20000, &o->hz);
    } else if (name == "--seconds") {
      ok = ParseNumber(value, 0.5, 600, &o->seconds);
    } else if (name == "--out-alt" || name == "--in-alt") {
      ok = ParseNumber(value, 2, 3, &number) && number == std::floor(number);
      (name == "--out-alt" ? o->out_alt : o->in_alt) = static_cast<int>(number);
    } else if (name == "--alts") {  // digits only: 42,53 = interface 4 alternate 2, interface 5 alternate 3
      for (size_t at = 0; ok && at < value.size(); at += 3) {
        ok = at + 2 <= value.size() && value[at] >= '2' && value[at] <= '5' && (value[at + 1] == '2' || value[at + 1] == '3');
        if (ok) o->alts[value[at] - '0'] = value[at + 1] - '0';
      }
    } else if (name == "--rates") {  // 86:0,85:48000
      for (const char* at = value.c_str(); ok && *at;) {
        char* end = nullptr;
        const long endpoint = std::strtol(at, &end, 16);
        ok = *end == ':' && (endpoint == 0x03 || endpoint == 0x04 || endpoint == 0x85 || endpoint == 0x86);
        if (!ok) break;
        const long hz = std::strtol(end + 1, &end, 10);
        ok = (hz == 0 || hz == 44100 || hz == 48000) && (!*end || *end == ',');
        o->rates.emplace_back(static_cast<int>(endpoint), static_cast<int>(hz));
        at = *end ? end + 1 : end;
      }
    } else if (name == "--start-rate") {
      ok = value == "44100" || value == "48000";
      o->start_rate = value == "44100" ? 44100 : 48000;
    } else if (name == "--send") {
      o->send = value == "1";
    } else if (name == "--folder") {
      o->folder = value;
    } else {
      std::printf("Unknown option %s\n", name.c_str());
      return false;
    }
    if (!ok) {
      std::printf("Bad value for %s: \"%s\"\n", name.c_str(), value.c_str());
      return false;
    }
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string command = argc > 1 ? argv[1] : "";
  const bool plays = command == "tone" || command == "both" || command == "order", records = command == "record" || command == "both";
  if (command == "selftest") return SelfTest();
  if (command == "info") return Info() ? 0 : 1;
  if (!plays && !records && command != "start" && command != "midi") {
    std::printf("%s", kUsage);
    return 2;
  }
  Options options;
  if (plays) options.outs = {2};
  if (records) options.ins = {4, 5};
  options.order_test = command == "order";
  if (!Parse(argc, argv, &options)) return 2;
  if (!plays) options.outs.clear();
  if (!records) options.ins.clear();

  SetConsoleCtrlHandler(OnCtrl, TRUE);
  SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
  Device device;
  std::string error;
  if (!device.Open(&error)) {
    std::printf("Can't use the Mbox 2: %s\n\n", error.c_str());
    Info();
    return 1;
  }
  if (!Start(&device, options.start_rate)) return 1;
  if (command == "midi") return Midi(&device, options);
  if (!plays && !records) return 0;
  if (options.order_test) {
    std::printf("Low tone (300 Hz) = big-endian, high tone (1200 Hz) = little-endian. Both at -33 dBFS.\n");
  } else if (plays) std::printf("Tone: %.0f Hz at %.0f dBFS. Keep the monitor level low.\n", options.hz, options.level);
  Session session(&device, options);
  if (!session.Run()) return 1;
  session.Report();
  return 0;
}
