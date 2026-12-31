// A USB/IP server (protocol 1.1.1) with one device: the virtual Mbox 2. A USB/IP client on the same computer
// (usbip-win2 on Windows, vhci-hcd on Linux) plugs it in. Listens on 127.0.0.1 only: the protocol has no security.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "device.h"

namespace mbox2usb {

class Server {
 public:
  // Event packets from the computer. Return false when there is no more room: they were taken, but the computer then
  // has to wait for ReleaseOut(). Called on the connection's thread.
  using OnOut = std::function<bool(const uint8_t* packets, size_t size)>;
  using Log = std::function<void(const std::string&)>;

  ~Server() { Stop(); }
  void set_high_speed(bool on) { high_speed_ = on; }  // before Start()
  void set_on_rate(std::function<void()> on_rate) { on_rate_ = std::move(on_rate); }  // the computer set a stream's rate; before Start()
  void set_on_detach(std::function<void()> on_detach) { on_detach_ = std::move(on_detach); }  // attached() became false; before Start()
  bool Start(uint16_t port, OnOut on_out, Log log, std::string* error);
  void Stop();
  // Event packets to the computer; dropped while nothing has the device open. Any thread.
  void Send(const uint8_t* packets, size_t size);
  void ReleaseOut();
  // The next `frames` of playback at play_rate() (stereo, 24-bit little-endian), silence where there is none. Whoever calls this is the
  // clock: a transfer only finishes once it was taken here, and the computer sends the next one then.
  void Pull(uint8_t* out, int frames);
  struct PlayStats {
    uint64_t frames = 0;  // of the computer's audio taken
    uint64_t gaps = 0;    // times it came too late, in the middle of playing
    uint64_t close = 0;   // times it came with less than half of the reserve left
    uint64_t refills = 0; // times it stayed a transfer short, see Server::Early()
    int least = 1 << 30;  // frames that were left when it came latest, without the gaps
    int fewest = 0;       // frames left waiting at the worst moment since the last call
    bool playing = false;
  };
  PlayStats play_stats();
  enum Input { kLine, kSpdif, kInputCount };
  // Recorded audio at record_rate(), in the format of Pull() and on the same clock; dropped while the computer isn't recording it.
  // `in` may be null: silence.
  void Push(Input input, const uint8_t* in, int frames);
  void Idle(bool play);  // 1 ms of silence for every input, and with `play` 1 ms of playback thrown away
  int play_rate();
  int record_rate(Input input);
  struct Open {
    int play, line;  // the rates of the streams the computer has open; 0: not open
  };
  Open open();
  struct RecordStats {
    uint64_t frames = 0;  // handed to the computer
    uint64_t gaps = 0;    // times audio was lost because the computer didn't fetch it
    bool recording = false;
  };
  RecordStats record_stats(Input input);
  bool attached() const { return attached_; }

 private:
  struct Urb {
    uint32_t sequence;
    uint32_t length;
  };
  struct Playback {
    uint32_t sequence;
    std::vector<uint8_t> packets;  // the packet descriptors as received
    uint32_t length;
    std::vector<uint8_t> data;     // the packets' audio, joined
    size_t taken;
    bool finished;                 // the computer was told so
  };
  struct Recording {
    uint32_t sequence;
    std::vector<uint8_t> packets;  // the packet descriptors as received
    std::vector<uint32_t> sizes;   // audio for each, in bytes
    size_t bytes;                  // of audio needed to finish it
  };
  struct Record {  // one of the inputs
    uint8_t alternate = 0;
    int rate = kDefaultRate;
    Milliseconds packets, idle;
    std::deque<Recording> transfers;  // waiting for audio
    std::deque<uint8_t> audio;        // waiting for a transfer or for the rest of one
    bool losing = false;              // the computer isn't fetching; one gap until it does again
    RecordStats stats;
    void Reset() {
      audio.clear();
      stats.recording = losing = false;
    }
  };
  struct Client {
    std::intptr_t socket;
    std::thread thread;
    std::atomic<bool> done{false};
  };
  void Accept();
  void Serve(Client* client);
  void Attached(std::intptr_t socket);
  void Write(std::intptr_t socket);
  void Play(uint32_t sequence, uint32_t length, const std::vector<uint8_t>& data, std::vector<uint8_t> packets);
  bool Control(const uint8_t setup[8], const std::vector<uint8_t>& data, std::vector<uint8_t>* reply);
  // With mutex_ held.
  void Queue(const std::vector<uint8_t>& reply);
  void Reply(uint32_t sequence, int32_t status, uint32_t actual, const uint8_t* data, size_t size);
  void Deliver();
  void Finish(Playback* played);
  void NewStream();
  size_t Early() const;
  void PushTo(Record* record, const uint8_t* in, int frames);
  void DeliverRecording(Record* record);

  bool high_speed_ = false;
  std::intptr_t listener_ = -1;
  std::thread accept_;
  std::vector<std::unique_ptr<Client>> clients_;  // accept thread; Stop() after it ended
  std::atomic<bool> stop_{false}, attached_{false};
  OnOut on_out_;
  std::function<void()> on_rate_, on_detach_;
  Log log_;

  // The attached connection, and everything below. Never held while sending: the Mbox 2's audio waits for it.
  std::mutex mutex_;
  std::intptr_t socket_ = -1;
  std::vector<uint8_t> outgoing_;    // replies for the thread in Write()
  std::condition_variable to_write_;
  std::deque<Urb> reads_;            // IN transfers waiting for MIDI
  std::deque<Urb> held_;             // OUT transfers finished once there is room
  std::deque<uint8_t> to_computer_;  // event packets
  uint8_t configuration_ = 0, play_alternate_ = 0;
  std::deque<Playback> playback_;
  size_t queued_ = 0;       // bytes of audio in playback_ not taken yet
  bool started_ = false;    // audio is being taken; before that a little has to collect
  bool ran_dry_ = false;    // it was, and ran out; a gap if more comes without a stop in between
  int waited_ = 0;          // frames of silence since the first transfer
  size_t most_sent_ = 0;    // the most the computer had sent without being told it was played, in this stream
  size_t recently_sent_ = 0, missing_ = 0;  // the same since sent_since_; how much less that was in the time before
  int64_t sent_since_ = 0;
  int64_t clock_ = 0;       // time pulled altogether, in 1/kClock ms
  int play_rate_ = kDefaultRate;
  Milliseconds play_idle_;
  PlayStats play_;
  Record records_[kInputCount];
};

}  // namespace mbox2usb
