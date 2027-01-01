#include "asio/engine.h"

#include <avrt.h>

#include <algorithm>

#include "asio/log.h"
#include "asio/names.h"
#include "mbox2probe/startup.h"

namespace mbox2::asio {
namespace {

constexpr uint8_t kOutInterface = 2, kInInterface = 4, kSpdifInterface = 5;
constexpr uint8_t kOutAlternate = 2, kInternalClock = 3, kFollowSpdif = 2;  // the latter two: input alternates
constexpr uint8_t kOutEndpoint = 0x03, kInEndpoint = 0x85, kSpdifEndpoint = 0x86;
constexpr int kSpdifDelay = 96;  // frames of silence the S/PDIF FIFO starts with
constexpr uint16_t kMaxPacket = 296;
constexpr int kMaxPacketFrames = 49;
constexpr int kDefaultSafetyMs = 6;   // Windows sometimes holds up the USB data for 4 to 6 ms, even on a quiet PC
// Windows gives the USB hardware only about 5 transfers at a time, however many are queued, and VBoxUSB reports the packets
// that miss their turn as sent. So a hold-up of 6 ms loses sound with transfers of 1 ms, but not with longer ones.
constexpr int kDefaultTransferMs = 2, kMaxTransferMs = 4;
constexpr int kInputSpare = 10;     // input packets queued beyond the output's, so a stall costs no input
constexpr int kWarmupPackets = 20;  // the first packets may be empty while the device starts
constexpr int kAlignWindow = 32;
constexpr uint64_t kAlignLimit = 1000;  // Open() gives up waiting for the exact queue after this many packets
constexpr int kMidiReads = 4;
constexpr int64_t kMidiRetry = 10'000'000, kMidiRetryMax = 1'000'000'000;  // ns; doubles with every failure in a row
constexpr int64_t kMidiCalm = 3'000'000'000;  // ns without a failure that end the row, also if nobody played
constexpr int kStuckMs = 25;        // without the end of a transfer, one of which ends every ms or two
constexpr int kOneStuckMs = 14;     // the same, while another pipe goes on
constexpr int kStartMs = 100;       // more than that at the start
constexpr int kRecoveries = 8;      // within a second, before giving up
constexpr int kLostAfter = 50;      // failed packets in a row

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

int Setting(const wchar_t* name, int fallback, int low, int high) {
  DWORD value = 0, size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
    return fallback;
  }
  return static_cast<int>(std::clamp<DWORD>(value, static_cast<DWORD>(low), static_cast<DWORD>(high)));
}

void SwapBytes(uint8_t* data, size_t bytes) {
  for (size_t i = 0; i + 3 <= bytes; i += 3) std::swap(data[i], data[i + 2]);
}

}  // namespace

// Converter and USB delays the engine can't see. Their sum, 177 frames, was measured with a cable from Mon Out L to
// line input 1 (asiotest --signal chirp): the same to the frame for every sweep, at every buffer size tried. How
// it divides between input and output is a guess, but aligning recordings only depends on the sum.
int Engine::QueueMs(int frames) const {
  const int n = Setting(L"TransferMs", kDefaultTransferMs, 1, kMaxTransferMs);
  const int ms = (frames + nominal_ - 1) / nominal_ + Setting(L"SafetyMs", kDefaultSafetyMs, 1, 20) + n - 1;
  return (ms + n - 1) / n * n;  // whole transfers
}
int Engine::input_latency(int frames) const { return frames + Setting(L"ExtraInputFrames", 64, 0, 4800); }
int Engine::output_latency(int frames) const {
  return QueueMs(frames) * hz_ / 1000 + Setting(L"ExtraOutputFrames", 113, 0, 4800);
}

bool Engine::Find(std::string* error) {
  const probe::DeviceState state = probe::FindDevice();
  if (!state.present) {
    *error = "No Mbox 2 found on USB. Plug it in and try again.";
    return false;
  }
  if (_stricmp(state.service.c_str(), "VBoxUSB") != 0 || state.problem) {
    *error = "The Mbox 2 needs its USB driver. As administrator: usbipd bind --force --hardware-id 0dba:3000";
    return false;
  }
  return true;
}

bool Engine::Open(int frames, int hz, Clock clock, MidiSide* midi, Client* client, std::string* error) {
  Close();
  hz_ = hz;
  nominal_ = hz / 1000;
  if (!Find(error)) return false;
  auto fail = [&] {
    Log("open: %s", error->c_str());
    device_.Close();
    return false;
  };
  if (!device_.Open(error)) return fail();
  if (!probe::StartMbox2(&device_, [](const std::string& line) { Log("%s", line.c_str()); }, error, hz)) return fail();
  frames_ = frames;
  client_ = client;
  midi_ = midi;
  if (!lock_ready_) InitializeCriticalSection(&lock_);
  lock_ready_ = true;
  ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (Stream(clock, error)) return true;
  Close();
  Log("open: %s", error->c_str());
  return false;
}

bool Engine::Restart(int hz, Clock clock, std::string* error) {
  if (!is_open()) return false;
  keep_midi_ = true;  // first: the thread looks at it once it has seen quit_
  quit_ = true;
  thread_.join();
  keep_midi_ = false;
  bool ok = !lost_;
  if (!ok) *error = failure_;
  ok = ok && device_.SelectAlternate(kOutInterface, 0, error) && device_.SelectAlternate(kInInterface, 0, error) &&
       (!spdif_ || device_.SelectAlternate(kSpdifInterface, 0, error));
  if (ok) {
    hz_ = hz;
    nominal_ = hz / 1000;
    probe::SetRate(&device_, [](const std::string& line) { Log("%s", line.c_str()); }, hz);
    ok = Stream(clock, error);
  }
  if (!ok) Close();
  return ok;
}

// The device is open, with all interfaces on alternate 0.
bool Engine::Stream(Clock clock, std::string* error) {
  const bool follow = spdif_ = clock == Clock::kSpdif;
  Log("clock: %s", follow ? "S/PDIF input" : "internal");
  if (!device_.SelectAlternate(kOutInterface, kOutAlternate, error) ||
      (spdif_ && !device_.SelectAlternate(kSpdifInterface, kFollowSpdif, error)) ||
      !device_.SelectAlternate(kInInterface, follow ? kFollowSpdif : kInternalClock, error)) {
    return false;
  }
  per_transfer_ = Setting(L"TransferMs", kDefaultTransferMs, 1, kMaxTransferMs);
  queue_ms_ = QueueMs(frames_);
  Log("%d ms per transfer, %d ms queued", per_transfer_, queue_ms_);
  quit_ = lost_ = streaming_ = false;
  running_ = false;
  position_ = 0;
  frames_this_second_ = measured_ = settled_rate_ = 0;
  settled_ = {};
  packets_ = callbacks_ = dropped_ = added_ = gaps_ = late_ = failed_ = 0;
  max_process_us_ = 0;
  ResetEvent(ready_);
  thread_ = std::thread([this] { Run(); });
  WaitForSingleObject(ready_, 5000);
  if (!streaming_) *error = "The Mbox 2 didn't start streaming" + (failure_.empty() ? "" : ": " + failure_) + ".";
  return streaming_;
}

void Engine::Start() {
  EnterCriticalSection(&lock_);
  position_ = 0;
  callbacks_ = 0;
  max_process_us_ = 0;
  running_ = true;
  LeaveCriticalSection(&lock_);
}

void Engine::Stop() {
  if (!is_open()) return;
  EnterCriticalSection(&lock_);
  running_ = false;
  LeaveCriticalSection(&lock_);
}

void Engine::Close() {
  if (thread_.joinable()) {
    quit_ = true;
    thread_.join();
    std::string ignored;
    device_.SelectAlternate(kOutInterface, 0, &ignored);
    device_.SelectAlternate(kInInterface, 0, &ignored);
    if (spdif_) device_.SelectAlternate(kSpdifInterface, 0, &ignored);
    const Stats s = stats();
    Log("closed after %llu ms: output ran dry %llu, output transfers failed %llu, packets left out %llu, added %llu, input packets lost %llu", s.periods,
        late_.load(), failed_.load(), s.input_dropped, s.input_realigns, s.capture_gaps);
  }
  if (!midi_transfers_.empty()) Drain(false);  // Restart() failed with MIDI still going
  device_.Close();
  if (ready_) CloseHandle(ready_);
  ready_ = nullptr;
  if (lock_ready_) DeleteCriticalSection(&lock_);
  lock_ready_ = false;
}

Engine::Stats Engine::stats() const {
  Stats s;
  s.periods = packets_;
  s.callbacks = callbacks_;
  s.input_dropped = dropped_;
  s.input_realigns = added_;
  s.capture_gaps = gaps_;
  s.late_periods = std::max(late_.load(), failed_.load());  // one stall shows up in both
  s.max_process_us = max_process_us_;
  s.measured_rate = measured_;
  s.settled_rate = settled_rate_;
  s.input_safety = queue_ms_ * hz_ / 1000 - frames_;
  s.input_age_frames = frames_;
  s.output_queue_frames = queue_ms_ * hz_ / 1000;
  return s;
}

void Engine::Run() {
  DWORD task = 0;
  HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  if (mmcss) AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_CRITICAL);
  bool ok = Prime();
  while (ok && !quit_) {
    if (midi_) {
      MendMidi(&midi_in_pipe_);
      MendMidi(&midi_out_pipe_);
      WriteMidi();
    }
    DWORD status = 0;
    const int64_t from = QpcNanoseconds();  // before looking, so that a pause of this thread doesn't count
    probe::IsoTransfer* transfer = device_.Wait(0, &status);
    if (!transfer) {
      idle_fewest_ = std::min(idle_fewest_, outputs_in_flight_);
      if (Stuck(from)) {
        ok = Recover();
        continue;
      }
      transfer = device_.Wait(5, &status);
    }
    if (!transfer) continue;
    if (int64_t* done = Done(transfer->address)) *done = QpcNanoseconds();
    if (transfer->address == probe::kMidiInEndpoint || transfer->address == probe::kMidiOutEndpoint) {
      OnMidi(transfer, status == ERROR_SUCCESS && !transfer->urb.error);
    } else if (transfer->address & 0x80) {
      --inputs_in_flight_;
      if (status != ERROR_SUCCESS) failure_ = "input: " + probe::Win32Text(status);
      ok = status == ERROR_SUCCESS && (transfer->address == kSpdifEndpoint ? OnSpdif(transfer) : OnInput(transfer));
    } else {
      --outputs_in_flight_;
      free_outputs_.push_back(transfer);
      bool bad = status != ERROR_SUCCESS || transfer->urb.error;
      uint64_t bytes = 0;
      for (int i = 0; i < per_transfer_; ++i) {
        bad = bad || transfer->urb.packets[i].status;
        bytes += transfer->urb.packets[i].length;
      }
      bad = bad || transfer->urb.length != bytes;  // never sent, though the status is OK
      if (bad) ++failed_;
    }
  }
  Drain(keep_midi_ && ok);
  if (!ok) {
    lost_ = true;
    Log("stream stopped: %s", failure_.c_str());
  }
  const bool was_streaming = streaming_;
  SetEvent(ready_);
  if (!ok && was_streaming) client_->DeviceLost();
  if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
}

int64_t* Engine::Done(uint8_t address) {
  return address == kInEndpoint ? &done_ns_[0] : address == kOutEndpoint ? &done_ns_[1] : address == kSpdifEndpoint ? &done_ns_[2] : nullptr;
}

// With no completion waiting: has an audio pipe ended no transfer for too long? If all are quiet, Windows may only be late, and the input
// queue still holds sound; if just one is, it's surely stuck.
bool Engine::Stuck(int64_t now) const {
  const int64_t* const end = done_ns_ + (spdif_ ? 3 : 2);
  const int64_t quiet = now - *std::min_element(done_ns_, end), busy = now - *std::max_element(done_ns_, end);
  return quiet > kStuckMs * 1'000'000LL || (quiet > kOneStuckMs * 1'000'000LL && busy < kOneStuckMs / 2 * 1'000'000LL);
}

// After Windows holds up the USB data, a transfer can just miss its turn. The USB hardware knows the time only as a count of ms that starts
// over at 2048, so that transfer and all behind it wait 2 s for the next round. Taking them back and starting again is much faster.
bool Engine::Recover() {
  const int64_t begin = QpcNanoseconds();
  const int64_t quiet = (begin - std::min({done_ns_[0], done_ns_[1], spdif_ ? done_ns_[2] : begin})) / 1'000'000;
  if (++recoveries_in_a_row_ > kRecoveries) {
    failure_ = "the USB transfers stopped";
    return false;
  }
  std::string ignored;
  device_.Abort(kInEndpoint, &ignored);
  device_.Abort(kOutEndpoint, &ignored);
  if (spdif_) device_.Abort(kSpdifEndpoint, &ignored);
  const int waiting = inputs_in_flight_ + outputs_in_flight_;
  DWORD status = 0;
  while (inputs_in_flight_ + outputs_in_flight_ > 0) {
    probe::IsoTransfer* transfer = device_.Wait(200, &status);
    if (!transfer) {
      failure_ = "the USB transfers didn't stop";
      return false;
    }
    if (transfer->address == probe::kMidiInEndpoint || transfer->address == probe::kMidiOutEndpoint) OnMidi(transfer, status == ERROR_SUCCESS && !transfer->urb.error);
    else --(transfer->address & 0x80 ? inputs_in_flight_ : outputs_in_flight_);
  }
  if (!Prime()) return false;
  if (streaming_) ++late_;
  const int64_t now = QpcNanoseconds();
  Log("the USB transfers were stuck for %lld ms: started again in %.1f ms, %d were waiting", quiet, static_cast<double>(now - begin) / 1e6, waiting);
  return true;
}

// Fills both queues. The output side starts one buffer of silence ahead, which is what makes the sum of the two FIFOs
// one buffer.
bool Engine::Prime() {
  transfers_.clear();
  free_outputs_.clear();
  input_.clear();
  input_.reserve(static_cast<size_t>(frames_ + 2 * kMaxPacketFrames) * kFrameBytes);
  output_.reserve(static_cast<size_t>(2 * frames_ + (kMaxTransferMs + 1) * kMaxPacketFrames) * kFrameBytes);
  output_.assign(static_cast<size_t>(frames_) * kFrameBytes, 0);
  block_out_.assign(static_cast<size_t>(frames_) * kFrameBytes, 0);
  spdif_fifo_.assign(static_cast<size_t>(kSpdifDelay) * kFrameBytes, 0);
  spdif_block_.assign(static_cast<size_t>(frames_) * kFrameBytes, 0);
  inputs_in_flight_ = outputs_in_flight_ = failures_in_a_row_ = window_ = leave_out_ = 0;
  idle_fewest_ = INT_MAX;
  last_submit_ns_ = due_ns_ = deadline_ns_ = 0;
  failure_.clear();
  for (int i = 0; i < queue_ms_ / per_transfer_ + 8; ++i) {
    transfers_.push_back(std::make_unique<probe::IsoTransfer>());
    transfers_.back()->address = kOutEndpoint;
    transfers_.back()->data.resize(size_t{kMaxPacket} * per_transfer_);
    free_outputs_.push_back(transfers_.back().get());
  }
  for (int i = 0; i < queue_ms_ / per_transfer_; ++i) {
    if (!SubmitOutput(nullptr, nullptr)) return false;
  }
  for (int i = 0; i < (queue_ms_ + kInputSpare + per_transfer_ - 1) / per_transfer_; ++i) {
    for (uint8_t endpoint : {kInEndpoint, kSpdifEndpoint}) {
      if (endpoint == kSpdifEndpoint && !spdif_) continue;
      transfers_.push_back(std::make_unique<probe::IsoTransfer>());
      transfers_.back()->address = endpoint;
      if (!device_.SubmitIn(transfers_.back().get(), kMaxPacket, per_transfer_, &failure_)) return false;
      ++inputs_in_flight_;
    }
  }
  for (int64_t& done : done_ns_) done = QpcNanoseconds() + kStartMs * 1'000'000LL;
  if (midi_ && midi_transfers_.empty()) {
    midi_parser_ = {};
    midi_errors_ = 0;
    midi_in_pipe_ = {probe::kMidiInEndpoint};
    midi_out_pipe_ = {probe::kMidiOutEndpoint};
    midi_in_bytes_ = midi_out_bytes_ = 0;
    midi_transfers_.push_back(std::make_unique<probe::IsoTransfer>());
    midi_transfers_.back()->address = probe::kMidiOutEndpoint;
    midi_out_pipe_.idle.push_back(midi_transfers_.back().get());
    for (int i = 0; i < kMidiReads; ++i) {
      midi_transfers_.push_back(std::make_unique<probe::IsoTransfer>());
      midi_transfers_.back()->address = probe::kMidiInEndpoint;
      ReadMidi(midi_transfers_.back().get());
    }
    midi_->Attach(true);
  }
  return true;
}

// One transfer of 1 ms packets with this many frames each; silence if data is null.
bool Engine::SubmitOutput(const uint8_t* data, const int* frames) {
  if (free_outputs_.empty()) return true;
  probe::IsoTransfer* transfer = free_outputs_.back();
  free_outputs_.pop_back();
  transfer->urb = probe::Urb{};
  uint32_t bytes = 0;
  for (int i = 0; i < per_transfer_; ++i) {
    probe::IsoPacket& packet = transfer->urb.packets[i];
    packet.offset = static_cast<uint16_t>(bytes);
    packet.length = static_cast<uint16_t>((data ? frames[i] : nominal_) * kFrameBytes);
    bytes += packet.length;
  }
  if (data) {
    std::copy(data, data + bytes, transfer->data.begin());
    SwapBytes(transfer->data.data(), bytes);
  } else {
    std::fill(transfer->data.begin(), transfer->data.end(), uint8_t{0});
  }
  if (!device_.SubmitOut(transfer, bytes, per_transfer_, &failure_)) {
    free_outputs_.push_back(transfer);
    return false;
  }
  ++outputs_in_flight_;
  return true;
}

// Copies the audio of an input transfer's packets, kMaxPacket bytes apart (their frames are 0 if there is none), and puts
// the transfer back into the queue.
bool Engine::Take(probe::IsoTransfer* transfer, uint8_t* data, int* frames, bool* failed) {
  for (int i = 0; i < per_transfer_; ++i, data += kMaxPacket) {
    frames[i] = 0;
    const probe::IsoPacket& packet = transfer->urb.packets[i];
    failed[i] = transfer->urb.error || packet.status;
    if (!failed[i] && packet.length % kFrameBytes == 0 && packet.length <= kMaxPacketFrames * kFrameBytes) {
      frames[i] = packet.length / kFrameBytes;
      std::copy_n(transfer->data.begin() + kMaxPacket * i, packet.length, data);
      SwapBytes(data, packet.length);
    }
  }
  if (!device_.SubmitIn(transfer, kMaxPacket, per_transfer_, &failure_)) return false;
  ++inputs_in_flight_;
  return true;
}

bool Engine::OnSpdif(probe::IsoTransfer* transfer) {
  uint8_t all[kMaxPacket * kMaxTransferMs];
  int frames[kMaxTransferMs];
  bool failed[kMaxTransferMs];
  if (!Take(transfer, all, frames, failed)) return false;
  for (int i = 0; i < per_transfer_; ++i) {
    uint8_t* const data = all + kMaxPacket * i;
    if (!frames[i]) {
      if (packets_ > kWarmupPackets) ++gaps_;
      std::fill(data, data + kMaxPacket, uint8_t{0});
      frames[i] = nominal_;
    }
    spdif_fifo_.insert(spdif_fifo_.end(), data, data + frames[i] * kFrameBytes);
  }
  return true;
}

bool Engine::OnInput(probe::IsoTransfer* transfer) {
  uint8_t all[kMaxPacket * kMaxTransferMs];
  int frames[kMaxTransferMs];
  bool failed[kMaxTransferMs];
  // Back into the queue first: the DAW's turn below may take most of a buffer's time.
  if (!Take(transfer, all, frames, failed)) return false;
  // A transfer can come late, but not early, so the earliest ones show the pace. The extra 0.1% lets it follow a slower clock.
  // VBoxUSB needs the next output 2 ms before its turn; 1 ms more is for being woken late.
  const int64_t arrived = QpcNanoseconds();
  due_ns_ = due_ns_ ? std::min(arrived, due_ns_ + per_transfer_ * 1'001'000LL) : arrived;
  deadline_ns_ = due_ns_ + (queue_ms_ - per_transfer_ - 3) * 1'000'000LL;
  const size_t block = static_cast<size_t>(frames_) * kFrameBytes;
  for (int i = 0; i < per_transfer_; ++i) {
    uint8_t* const data = all + kMaxPacket * i;
    failures_in_a_row_ = failed[i] ? failures_in_a_row_ + 1 : 0;
    if (failures_in_a_row_ >= kLostAfter) {
      failure_ = "the Mbox 2 stopped answering";
      return false;
    }
    const uint64_t count = ++packets_;
    if (!frames[i]) {  // lost: silence of the usual length keeps the timing
      if (count > kWarmupPackets) ++gaps_;
      std::fill(data, data + kMaxPacket, uint8_t{0});
      frames[i] = nominal_;
    }
    frames_this_second_ += frames[i];
    settled_.Add(frames[i]);
    settled_rate_ = settled_.hz();
    if (count % 1000 == 0) {
      measured_ = frames_this_second_;
      recoveries_in_a_row_ = 0;
      frames_this_second_ = 0;
    }
    input_.insert(input_.end(), data, data + frames[i] * kFrameBytes);
    while (input_.size() >= block) Block();
  }
  return Send(frames);
}

// Answers an input transfer with an output transfer of the same packet sizes.
bool Engine::Send(const int* frames) {
  size_t bytes = 0;
  for (int i = 0; i < per_transfer_; ++i) bytes += static_cast<size_t>(frames[i]) * kFrameBytes;
  bool ok = true;
  // Judged by the clock: after a stall the outputs' completions are still waiting behind this input's, so
  // outputs_in_flight_ looks full although the device has run out.
  const int64_t now = QpcNanoseconds();
  if (last_submit_ns_ && now - last_submit_ns_ > (queue_ms_ - 1) * 1'000'000LL) ++late_;
  last_submit_ns_ = now;
  if (leave_out_ > 0 || outputs_in_flight_ > queue_ms_ / per_transfer_ + 2) {  // the latter: catching up after a stall
    ++dropped_;
    if (leave_out_ > 0) --leave_out_;
  } else {
    ok = SubmitOutput(output_.data(), frames);
  }
  output_.erase(output_.begin(), output_.begin() + static_cast<std::ptrdiff_t>(bytes));

  return ok && (leave_out_ > 0 || ++window_ < kAlignWindow || Align());
}

bool Engine::Align() {
  const int off = idle_fewest_ == INT_MAX ? 0 : idle_fewest_ - queue_ms_ / per_transfer_;
  const bool measured = idle_fewest_ != INT_MAX;
  idle_fewest_ = INT_MAX;
  window_ = 0;
  if (!streaming_ && packets_ >= kWarmupPackets && ((measured && off == 0) || packets_ >= kAlignLimit)) {
    dropped_ = added_ = late_ = failed_ = gaps_ = 0;  // count from here: starting up isn't a glitch
    streaming_ = true;
    SetEvent(ready_);
  }
  leave_out_ = std::max(off, 0);
  for (int i = off; i < 0; ++i) {
    if (!SubmitOutput(nullptr, nullptr)) return false;
    ++added_;
  }
  return true;
}

// Hands the DAW one buffer (or throws the input away and queues silence while stopped).
void Engine::Block() {
  const size_t block = static_cast<size_t>(frames_) * kFrameBytes;
  if (spdif_) {
    const size_t have = std::min(block, spdif_fifo_.size());
    if (have < block && streaming_) ++gaps_;
    std::copy_n(spdif_fifo_.begin(), have, spdif_block_.begin());
    std::fill(spdif_block_.begin() + static_cast<std::ptrdiff_t>(have), spdif_block_.end(), uint8_t{0});
    spdif_fifo_.erase(spdif_fifo_.begin(), spdif_fifo_.begin() + static_cast<std::ptrdiff_t>(have));
    // More than twice the usual delay left over: packets went missing on the analog side. Get back to the delay.
    constexpr size_t kDelayBytes = static_cast<size_t>(kSpdifDelay) * kFrameBytes;
    if (spdif_fifo_.size() > 2 * kDelayBytes) {
      if (streaming_) ++gaps_;
      spdif_fifo_.erase(spdif_fifo_.begin(), spdif_fifo_.end() - static_cast<std::ptrdiff_t>(kDelayBytes));
    }
  }
  EnterCriticalSection(&lock_);
  if (running_) {
    const int64_t begin = QpcNanoseconds();
    client_->Process(input_.data(), spdif_ ? spdif_block_.data() : nullptr, block_out_.data(), frames_, position_, begin);
    position_ += frames_;
    ++callbacks_;
    max_process_us_ = std::max(max_process_us_.load(), static_cast<double>(QpcNanoseconds() - begin) / 1000);
  } else {
    std::fill(block_out_.begin(), block_out_.end(), uint8_t{0});
  }
  LeaveCriticalSection(&lock_);
  output_.insert(output_.end(), block_out_.begin(), block_out_.end());
  input_.erase(input_.begin(), input_.begin() + static_cast<std::ptrdiff_t>(block));
}

void Engine::ReadMidi(probe::IsoTransfer* transfer) {
  std::string error;
  if (device_.SubmitPipe(transfer, probe::kInterrupt, probe::kMidiPacket, &error)) {
    ++midi_in_pipe_.in_flight;
    return;
  }
  midi_in_pipe_.idle.push_back(transfer);
  MidiFailed(&midi_in_pipe_, error);
}

// Its other transfers fail as well then, which is the same failure.
void Engine::MidiFailed(MidiPipe* pipe, const std::string& error) {
  ++midi_errors_;
  if (pipe->broken) return;
  pipe->broken = true;
  const int64_t now = QpcNanoseconds();
  if (now - pipe->retry_at > kMidiCalm) pipe->failures = 0;
  pipe->retry_at = now + std::min(kMidiRetry << std::min(pipe->failures, 10), kMidiRetryMax);
  const char* name = pipe == &midi_in_pipe_ ? "in" : "out";
  if (++pipe->failures <= 3) Log("MIDI %s: %s; trying again", name, error.c_str());
  std::string ignored;
  if (pipe->in_flight) device_.Abort(pipe->address, &ignored);
}

void Engine::MendMidi(MidiPipe* pipe) {
  if (!pipe->broken || pipe->in_flight || QpcNanoseconds() < pipe->retry_at) return;
  pipe->broken = false;
  std::string error;
  if (!device_.Clear(pipe->address, &error)) {
    MidiFailed(pipe, error);
    return;
  }
  if (pipe != &midi_in_pipe_) return;  // WriteMidi() goes on
  std::vector<probe::IsoTransfer*> idle;
  idle.swap(pipe->idle);
  for (probe::IsoTransfer* transfer : idle) {
    if (pipe->broken) pipe->idle.push_back(transfer);
    else ReadMidi(transfer);
  }
}

void Engine::OnMidi(probe::IsoTransfer* transfer, bool ok) {
  MidiPipe& pipe = transfer->address == probe::kMidiOutEndpoint ? midi_out_pipe_ : midi_in_pipe_;
  --pipe.in_flight;
  if (!ok) {
    pipe.idle.push_back(transfer);
    MidiFailed(&pipe, "USB error " + std::to_string(transfer->urb.error));
    return;
  }
  if (!pipe.broken) pipe.failures = 0;
  if (&pipe == &midi_out_pipe_) {
    pipe.idle.push_back(transfer);
    return;
  }
  std::vector<uint8_t> bytes;
  probe::UnpackMidi(transfer->data.data(), std::min<size_t>(static_cast<size_t>(transfer->urb.length), transfer->data.size()), &bytes);
  if (!midi_in_bytes_ && !bytes.empty()) Log("first MIDI in");
  midi_in_bytes_ += bytes.size();
  for (uint8_t byte : bytes) {
    midi_parser_.Feed(byte, [this](const uint8_t* message, size_t size) { midi_->PutIncoming(message, size); });
  }
  if (pipe.broken) pipe.idle.push_back(transfer);
  else ReadMidi(transfer);
}

void Engine::WriteMidi() {
  MidiPipe& pipe = midi_out_pipe_;
  if (pipe.broken || pipe.idle.empty()) return;
  uint8_t bytes[probe::kMidiPacket / 4 * 3];
  const size_t size = midi_->TakeOutgoing(bytes, sizeof bytes);
  if (!size) return;
  if (!midi_out_bytes_) Log("first MIDI out");
  midi_out_bytes_ += size;
  probe::IsoTransfer* const transfer = pipe.idle.back();
  transfer->data.clear();
  probe::PackMidi(bytes, size, &transfer->data);
  std::string error;
  if (!device_.SubmitPipe(transfer, probe::kBulk, static_cast<uint32_t>(transfer->data.size()), &error)) {
    MidiFailed(&pipe, error);
    return;
  }
  pipe.idle.pop_back();
  ++pipe.in_flight;
}

// Waits until the driver has let go of every transfer's buffer, or only of the audio's.
void Engine::Drain(bool keep_midi) {
  std::string ignored;
  DWORD status = 0;
  auto audio = [&](DWORD timeout) {
    while (inputs_in_flight_ + outputs_in_flight_ > 0) {
      probe::IsoTransfer* transfer = device_.Wait(timeout, &status);
      if (!transfer) return false;
      if (transfer->address == probe::kMidiInEndpoint || transfer->address == probe::kMidiOutEndpoint) OnMidi(transfer, status == ERROR_SUCCESS && !transfer->urb.error);
      else --(transfer->address & 0x80 ? inputs_in_flight_ : outputs_in_flight_);
    }
    return true;
  };
  if (keep_midi) {
    if (audio(200)) {
      transfers_.clear();
      free_outputs_.clear();
      return;
    }
    lost_ = true;
    failure_ = "the audio didn't stop";
  }
  if (!midi_transfers_.empty()) {
    Log("MIDI: %llu bytes in, %llu out, %d USB errors, %d transfers waiting%s", midi_in_bytes_, midi_out_bytes_,
        midi_errors_, midi_in_pipe_.in_flight + midi_out_pipe_.in_flight, midi_out_pipe_.in_flight ? ", output stuck or busy" : "");
    midi_->Attach(false);
    device_.Abort(probe::kMidiInEndpoint, &ignored);  // a read only ends when something arrives
    if (midi_out_pipe_.in_flight) device_.Abort(probe::kMidiOutEndpoint, &ignored);
  }
  int left = inputs_in_flight_ + outputs_in_flight_ + midi_in_pipe_.in_flight + midi_out_pipe_.in_flight;
  while (left > 0 && device_.Wait(200, &status)) --left;
  if (left > 0) {
    device_.Abort(kInEndpoint, &ignored);
    device_.Abort(kOutEndpoint, &ignored);
    if (spdif_) device_.Abort(kSpdifEndpoint, &ignored);
    while (left > 0 && device_.Wait(1000, &status)) --left;
  }
  if (left > 0) {
    Log("%d transfers never finished", left);
    for (auto* list : {&transfers_, &midi_transfers_}) {
      for (auto& transfer : *list) static_cast<void>(transfer.release());  // still the driver's: leak, don't free
    }
  }
  transfers_.clear();
  midi_transfers_.clear();
  free_outputs_.clear();
  inputs_in_flight_ = outputs_in_flight_ = 0;
  midi_in_pipe_ = {probe::kMidiInEndpoint};
  midi_out_pipe_ = {probe::kMidiOutEndpoint};
}

}  // namespace mbox2::asio
