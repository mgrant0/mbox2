#include "server.h"

#include <algorithm>
#include <cstring>

#include "device.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen_t = int;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace mbox2usb {
namespace {

constexpr uint16_t kVersion = 0x0111;
constexpr uint16_t kListRequest = 0x8005, kListReply = 0x0005, kImportRequest = 0x8003, kImportReply = 0x0003;
constexpr uint32_t kSubmit = 1, kUnlink = 2, kSubmitReply = 3, kUnlinkReply = 4;
constexpr int32_t kStall = -32, kUnlinked = -104;  // Linux's EPIPE and ECONNRESET, whatever the system
constexpr uint32_t kMaxTransfer = 1 << 20;
constexpr size_t kMaxQueued = 256 * 1024;  // bytes for a computer that has stopped reading
constexpr size_t kMaxOutgoing = 4 << 20;   // the same, for replies; then the connection ends
constexpr int kSendTimeout = 3000;         // ms without the computer reading anything; then too
constexpr char kBusId[] = "1-1";
constexpr size_t kHeader = 48;
constexpr uint32_t kMaxPackets = 1024;
// Playback starts once this much waits, or after kStartWait for a computer that sends less at a time.
constexpr size_t kStartMs = 10;
constexpr int kStartWait = 5 * 48;
// A transfer counts as played this long before its end, so the next one comes in time. See Early().
constexpr size_t kEarlyMs = 10;
// Recorded audio kept for a computer that has no transfer waiting.
constexpr size_t kMaxRecorded = 20 * 48 * kFrameBytes;
constexpr int64_t kClock = 7056;  // a frame is a whole number of these at both rates
constexpr int64_t kSentWindow = 200 * kClock;

#ifdef _WIN32
void CloseSocket(std::intptr_t s) { closesocket(static_cast<SOCKET>(s)); }
constexpr int kBoth = SD_BOTH, kSendFlags = 0;
SOCKET Raw(std::intptr_t s) { return static_cast<SOCKET>(s); }
#else
void CloseSocket(std::intptr_t s) { close(static_cast<int>(s)); }
constexpr int kBoth = SHUT_RDWR, kSendFlags = MSG_NOSIGNAL;
int Raw(std::intptr_t s) { return static_cast<int>(s); }
#endif

// Ends a connection for both sides, and whatever a thread is doing with it.
void Disconnect(std::intptr_t s) {
  shutdown(Raw(s), kBoth);
#ifdef _WIN32
  CancelIoEx(reinterpret_cast<HANDLE>(s), nullptr);  // without this a recv() that is waiting goes on
#endif
}

bool ReadAll(std::intptr_t s, void* data, size_t size) {
  char* at = static_cast<char*>(data);
  while (size) {
    const auto got = recv(Raw(s), at, static_cast<int>(size), 0);
    if (got <= 0) return false;
    at += got;
    size -= static_cast<size_t>(got);
  }
  return true;
}
bool WriteAll(std::intptr_t s, const std::vector<uint8_t>& data) {
  size_t at = 0;
  while (at < data.size()) {
    const auto sent = send(Raw(s), reinterpret_cast<const char*>(data.data() + at), static_cast<int>(data.size() - at), kSendFlags);
    if (sent <= 0) return false;
    at += static_cast<size_t>(sent);
  }
  return true;
}
void Put16(std::vector<uint8_t>* out, uint32_t v) {
  out->push_back(static_cast<uint8_t>(v >> 8));
  out->push_back(static_cast<uint8_t>(v));
}
void Put32(std::vector<uint8_t>* out, uint32_t v) {
  Put16(out, v >> 16);
  Put16(out, v & 0xFFFF);
}
void PutText(std::vector<uint8_t>* out, const char* text, size_t field) {
  const size_t size = std::min(std::strlen(text), field - 1);
  out->insert(out->end(), text, text + size);
  out->insert(out->end(), field - size, 0);
}
uint32_t Get32(const uint8_t* p) { return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | p[3]; }

void PutDevice(std::vector<uint8_t>* out, bool high_speed) {
  PutText(out, "/virtual/mbox2", 256);
  PutText(out, kBusId, 32);
  Put32(out, 1);  // bus
  Put32(out, 1);  // device
  Put32(out, high_speed ? 3 : 2);
  Put16(out, kVendor);
  Put16(out, kProduct);
  Put16(out, kRelease);
  for (int b : {0, 0, 0, 0, 1, 5}) out->push_back(static_cast<uint8_t>(b));  // class, subclass, protocol, configuration, 1 of them, 5 interfaces
}

}  // namespace

bool Server::Start(uint16_t port, OnOut on_out, Log log, std::string* error) {
#ifdef _WIN32
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data)) {
    *error = "Winsock didn't start";
    return false;
  }
#endif
  on_out_ = std::move(on_out);
  log_ = std::move(log);
  listener_ = static_cast<std::intptr_t>(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const int on = 1;
#ifdef _WIN32
  setsockopt(Raw(listener_), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof on);
#else
  setsockopt(Raw(listener_), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#endif
  if (listener_ == -1 || bind(Raw(listener_), reinterpret_cast<sockaddr*>(&address), sizeof address) || listen(Raw(listener_), 4)) {
    *error = "port " + std::to_string(port) + " can't be used; is another copy running?";
    if (listener_ != -1) CloseSocket(listener_);
    listener_ = -1;
#ifdef _WIN32
    WSACleanup();
#endif
    return false;
  }
  stop_ = false;
  accept_ = std::thread([this] { Accept(); });
  return true;
}

void Server::Stop() {
  if (listener_ == -1) return;
  stop_ = true;
  shutdown(Raw(listener_), kBoth);
  CloseSocket(listener_);
  accept_.join();
  for (auto& client : clients_) Disconnect(client->socket);
  for (auto& client : clients_) {
    client->thread.join();
    CloseSocket(client->socket);
  }
  clients_.clear();
  listener_ = -1;
#ifdef _WIN32
  WSACleanup();
#endif
}

void Server::Accept() {
  while (!stop_) {
    const std::intptr_t s = static_cast<std::intptr_t>(accept(Raw(listener_), nullptr, nullptr));
    if (s == -1) {
      if (!stop_) std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    for (auto it = clients_.begin(); it != clients_.end();) {
      if ((*it)->done) {
        (*it)->thread.join();
        CloseSocket((*it)->socket);
        it = clients_.erase(it);
      } else {
        ++it;
      }
    }
    const int on = 1;
    setsockopt(Raw(s), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
#ifdef _WIN32
    const DWORD timeout = kSendTimeout;
#else
    const timeval timeout{kSendTimeout / 1000, 0};
#endif
    setsockopt(Raw(s), SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    clients_.push_back(std::make_unique<Client>());
    Client* client = clients_.back().get();
    client->socket = s;
    client->thread = std::thread([this, client] {
      Serve(client);
      shutdown(Raw(client->socket), kBoth);
      client->done = true;
    });
  }
}

void Server::Serve(Client* client) {
  uint8_t head[8];
  while (ReadAll(client->socket, head, sizeof head)) {
    const uint16_t code = static_cast<uint16_t>(head[2] << 8 | head[3]);
    std::vector<uint8_t> reply;
    Put16(&reply, kVersion);
    if (code == kListRequest) {
      Put16(&reply, kListReply);
      Put32(&reply, 0);
      Put32(&reply, 1);
      PutDevice(&reply, high_speed_);
      for (const auto& classes : kInterfaceClasses) {
        reply.insert(reply.end(), classes, classes + 3);
        reply.push_back(0);
      }
      if (!WriteAll(client->socket, reply)) return;
    } else if (code == kImportRequest) {
      char bus[33] = {};
      if (!ReadAll(client->socket, bus, 32)) return;
      bool expected = false;
      const bool found = !std::strcmp(bus, kBusId);
      const bool ok = found && attached_.compare_exchange_strong(expected, true);
      Put16(&reply, kImportReply);
      Put32(&reply, ok ? 0 : found ? 2 : 4);  // 2: in use, 4: no such device
      if (ok) PutDevice(&reply, high_speed_);
      const bool written = WriteAll(client->socket, reply);
      if (!ok) return;
      if (written) Attached(client->socket);
      attached_ = false;
      if (on_detach_) on_detach_();
      return;
    } else {
      return;
    }
  }
}

// Sends the replies of the attached connection, so nothing else has to wait for the computer.
void Server::Write(std::intptr_t s) {
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#endif
  std::vector<uint8_t> batch;
  while (true) {
    {
      std::unique_lock lock(mutex_);
      to_write_.wait(lock, [this] { return socket_ == -1 || !outgoing_.empty(); });
      if (socket_ == -1) return;
      batch.clear();
      batch.swap(outgoing_);  // two buffers taking turns: no new memory after a while
    }
    if (WriteAll(s, batch)) continue;
    log_("the computer doesn't read any more");
    Disconnect(s);  // Attached() ends
    return;
  }
}

void Server::Queue(const std::vector<uint8_t>& reply) {
  if (socket_ == -1) return;
  if (outgoing_.size() + reply.size() > kMaxOutgoing) {
    Disconnect(socket_);
    return;
  }
  outgoing_.insert(outgoing_.end(), reply.begin(), reply.end());
  to_write_.notify_one();
}

void Server::Attached(std::intptr_t s) {
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);  // Windows' audio comes in here, in time or not
#endif
  {
    std::lock_guard lock(mutex_);
    socket_ = s;
    outgoing_.clear();
    configuration_ = play_alternate_ = 0;
    play_rate_ = kDefaultRate;
    for (Record& record : records_) record.alternate = 0, record.rate = kDefaultRate;
  }
  log_("plugged in");
  std::thread writer([this, s] { Write(s); });
  uint8_t h[kHeader];
  std::vector<uint8_t> data;
  while (ReadAll(s, h, sizeof h)) {
    const uint32_t command = Get32(h), sequence = Get32(h + 4), in = Get32(h + 12), endpoint = Get32(h + 16);
    if (command == kUnlink) {
      const uint32_t target = Get32(h + 20);
      std::lock_guard lock(mutex_);
      bool removed = false;
      for (auto* queue : {&reads_, &held_}) {
        for (auto it = queue->begin(); it != queue->end() && !removed; ++it) {
          if (it->sequence != target) continue;
          queue->erase(it);
          removed = true;
          break;
        }
      }
      for (auto it = playback_.begin(); it != playback_.end() && !removed; ++it) {
        if (it->sequence != target || it->finished) continue;
        queued_ -= it->data.size() - it->taken;
        playback_.erase(it);
        removed = true;
        break;
      }
      for (Record& record : records_) {
        for (auto it = record.transfers.begin(); it != record.transfers.end() && !removed; ++it) {
          if (it->sequence != target) continue;
          record.transfers.erase(it);
          removed = true;
          break;
        }
      }
      std::vector<uint8_t> reply;
      Put32(&reply, kUnlinkReply);
      Put32(&reply, sequence);
      for (int i = 0; i < 3; ++i) Put32(&reply, 0);
      Put32(&reply, static_cast<uint32_t>(removed ? kUnlinked : 0));
      reply.resize(kHeader);
      Queue(reply);
      continue;
    }
    if (command != kSubmit) {
      log_("unknown USB/IP command; unplugged");
      break;
    }
    const uint32_t length = Get32(h + 24), packets = Get32(h + 32);
    const uint32_t count = packets == 0xFFFFFFFF ? 0 : packets;  // isochronous packets
    if (length > kMaxTransfer || count > kMaxPackets) {
      log_("unexpected transfer; unplugged");
      break;
    }
    data.assign(in ? 0 : length, 0);
    if (!data.empty() && !ReadAll(s, data.data(), data.size())) break;

    std::vector<uint8_t> descriptors(count * 16u);
    if (count && !ReadAll(s, descriptors.data(), descriptors.size())) break;

    if (!in && endpoint == kPlayEndpoint && count) {
      Play(sequence, length, data, std::move(descriptors));
    } else if (in && (endpoint == (kRecordEndpoint & 0xF) || endpoint == (kSpdifEndpoint & 0xF)) && count) {
      Record& record = records_[endpoint == (kSpdifEndpoint & 0xF) ? kSpdif : kLine];
      Recording r{sequence, std::move(descriptors), {}, 0};
      std::lock_guard lock(mutex_);
      for (size_t i = 0; i < r.packets.size(); i += 16) {  // 1 ms each, whatever room there is beyond that
        const uint32_t frames = std::min<uint32_t>(Get32(&r.packets[i + 4]) / kFrameBytes, static_cast<uint32_t>(record.packets.Next(record.rate)));
        r.sizes.push_back(frames * kFrameBytes);
        r.bytes += r.sizes.back();
      }
      record.transfers.push_back(std::move(r));
      record.stats.recording = true;
      record.losing = false;
      DeliverRecording(&record);
    } else if (count) {
      log_("isochronous transfer to the wrong endpoint; unplugged");
      break;
    } else if (endpoint == 0) {
      std::vector<uint8_t> reply;
      const bool sets_rate = h[40] == 0x22 && on_rate_;
      std::unique_lock lock(mutex_);
      if (!Control(h + 40, data, &reply)) {
        Reply(sequence, kStall, 0, nullptr, 0);
      } else if (in) {
        const size_t size = std::min<size_t>(reply.size(), length);
        Reply(sequence, 0, static_cast<uint32_t>(size), reply.data(), size);
      } else {
        Reply(sequence, 0, length, nullptr, 0);
      }
      lock.unlock();
      if (sets_rate) on_rate_();
    } else if (in && endpoint == (kInEndpoint & 0xF)) {
      std::lock_guard lock(mutex_);
      reads_.push_back({sequence, length});
      Deliver();
    } else if (!in && endpoint == kOutEndpoint) {
      {
        std::lock_guard lock(mutex_);
        held_.push_back({sequence, length});  // first, so a ReleaseOut() meanwhile isn't lost
      }
      if (on_out_(data.data(), data.size())) ReleaseOut();
    } else {
      std::lock_guard lock(mutex_);
      Reply(sequence, kStall, 0, nullptr, 0);
    }
  }
  Disconnect(s);
  std::unique_lock lock(mutex_);
  socket_ = -1;
  to_write_.notify_one();
  reads_.clear();
  held_.clear();
  to_computer_.clear();
  playback_.clear();
  queued_ = 0;
  started_ = ran_dry_ = false;
  play_alternate_ = 0;
  for (Record& record : records_) {
    record.alternate = 0;
    record.transfers.clear();
    record.Reset();
  }
  lock.unlock();
  writer.join();
  log_("unplugged");
}

bool Server::Control(const uint8_t setup[8], const std::vector<uint8_t>& data, std::vector<uint8_t>* reply) {
  const uint8_t type = setup[0], request = setup[1], low = setup[2], high = setup[3];
  if (((type == 0x22 && request == 1) || (type == 0xA2 && request == 0x81)) && high == 1) {  // set or get an endpoint's rate
    Record* const record = setup[4] == kRecordEndpoint ? &records_[kLine] : setup[4] == kSpdifEndpoint ? &records_[kSpdif] : nullptr;
    if (!record && setup[4] != kPlayEndpoint) return false;
    int& rate = record ? record->rate : play_rate_;
    if (type == 0xA2) {
      for (int b = 0; b < 3; ++b) reply->push_back(static_cast<uint8_t>(rate >> 8 * b));
      return true;
    }
    if (data.size() < 3) return false;
    const int wanted = data[0] | data[1] << 8 | data[2] << 16;
    if (std::find(std::begin(kRates), std::end(kRates), wanted) == std::end(kRates)) return false;
    if (record && wanted != rate) record->audio.clear();
    rate = wanted;
    return true;
  }
  if ((type & 0x60) != 0) return false;  // no other class or vendor requests
  Record* const record = setup[4] == kRecordInterface ? &records_[kLine] : setup[4] == kSpdifInterface ? &records_[kSpdif] : nullptr;
  switch (request) {
    case 0:  // get status: bus powered, nothing halted
      reply->assign(2, 0);
      return true;
    case 1:    // clear feature (an endpoint's halt)
    case 3:    // set feature
      return true;
    case 6:  // get descriptor
      if (high == 1) *reply = DeviceDescriptor();
      if (high == 2 && low == 0) *reply = ConfigurationDescriptor(high_speed_);
      if (high == 6 && high_speed_) *reply = {10, 6, 0x10, 0x01, 0, 0, 0, 64, 1, 0};  // at the other speed
      if (high == 3) *reply = StringDescriptor(low);
      return !reply->empty();
    case 8:
      reply->assign(1, configuration_);
      return true;
    case 9:
      if (low > 1) return false;
      configuration_ = low;
      return true;
    case 10:  // get interface
      reply->assign(1, setup[4] == kPlayInterface ? play_alternate_ : record ? record->alternate : uint8_t{0});
      return true;
    case 11:  // set interface
      if (setup[4] != kPlayInterface && !record) return low == 0;
      if (low > 1) return false;
      if (record) {
        record->alternate = low;
        record->Reset();
        return true;
      }
      play_alternate_ = low;
      while (!playback_.empty() && playback_.front().finished) {  // the rest of the old stream
        queued_ -= playback_.front().data.size() - playback_.front().taken;
        playback_.pop_front();
      }
      started_ = ran_dry_ = false;
      waited_ = 0;
      NewStream();
      return true;
    default:
      return false;
  }
}

void Server::Reply(uint32_t sequence, int32_t status, uint32_t actual, const uint8_t* data, size_t size) {
  if (socket_ == -1) return;
  std::vector<uint8_t> reply;
  reply.reserve(kHeader + size);
  Put32(&reply, kSubmitReply);
  Put32(&reply, sequence);
  for (int i = 0; i < 3; ++i) Put32(&reply, 0);
  Put32(&reply, static_cast<uint32_t>(status));
  Put32(&reply, actual);
  reply.resize(kHeader);
  if (size) reply.insert(reply.end(), data, data + size);
  Queue(reply);
}

void Server::Deliver() {
  while (!reads_.empty() && to_computer_.size() >= 4) {
    const Urb urb = reads_.front();
    reads_.pop_front();
    // At most a packet's worth, and never one that is exactly full: a longer transfer would wait for more.
    const size_t size = std::min<size_t>({to_computer_.size(), urb.length, urb.length > PacketBytes(high_speed_) ? PacketBytes(high_speed_) - 4u : PacketBytes(high_speed_)}) & ~size_t{3};
    const std::vector<uint8_t> data(to_computer_.begin(), to_computer_.begin() + static_cast<std::ptrdiff_t>(size));
    to_computer_.erase(to_computer_.begin(), to_computer_.begin() + static_cast<std::ptrdiff_t>(size));
    Reply(urb.sequence, 0, static_cast<uint32_t>(size), data.data(), data.size());
  }
}

void Server::Send(const uint8_t* packets, size_t size) {
  std::lock_guard lock(mutex_);
  if (socket_ == -1 || !configuration_ || to_computer_.size() + size > kMaxQueued) return;
  to_computer_.insert(to_computer_.end(), packets, packets + size);
  Deliver();
}

void Server::ReleaseOut() {
  std::lock_guard lock(mutex_);
  for (const Urb& urb : held_) Reply(urb.sequence, 0, urb.length, nullptr, 0);
  held_.clear();
}

void Server::Play(uint32_t sequence, uint32_t length, const std::vector<uint8_t>& data, std::vector<uint8_t> packets) {
  Playback p{sequence, std::move(packets), length, {}, 0, false};
  p.data.reserve(data.size());
  for (size_t i = 0; i + 16 <= p.packets.size(); i += 16) {
    const size_t offset = Get32(&p.packets[i]);
    size_t size = Get32(&p.packets[i + 4]);
    if (offset > data.size() || size > data.size() - offset) continue;
    size -= size % kFrameBytes;
    p.data.insert(p.data.end(), data.begin() + static_cast<std::ptrdiff_t>(offset), data.begin() + static_cast<std::ptrdiff_t>(offset + size));
  }
  std::lock_guard lock(mutex_);
  if (playback_.empty() && !started_) waited_ = 0;
  if (ran_dry_) ++play_.gaps;
  if (started_) {
    const int left = static_cast<int>(queued_ / kFrameBytes);
    play_.least = std::min(play_.least, left);
    if (left < static_cast<int>(kEarlyMs) * play_rate_ / 2000) ++play_.close;
  }
  ran_dry_ = false;
  queued_ += p.data.size();
  size_t sent = p.data.size();
  for (const Playback& q : playback_) sent += q.finished ? 0 : q.data.size() - q.taken;
  most_sent_ = std::max(most_sent_, sent);
  recently_sent_ = std::max(recently_sent_, sent);
  if (clock_ - sent_since_ >= kSentWindow) {
    const size_t missing = most_sent_ - recently_sent_;
    if (!missing_ && missing >= most_sent_ / 4) ++play_.refills;
    missing_ = missing >= most_sent_ / 4 ? missing : 0;
    recently_sent_ = 0;
    sent_since_ = clock_;
  }
  playback_.push_back(std::move(p));
}

void Server::NewStream() {
  most_sent_ = recently_sent_ = missing_ = 0;
  sent_since_ = clock_;
}

// How much sound may be left, in bytes, when a transfer is reported as played. Windows has two transfers of 10 ms. Sometimes it skips
// a turn, and the next one comes only after the last was reported: the rest bridges that. It then often stays one transfer short until
// the stream ends; reporting that much earlier brings the rest back, and the delay to what it was. A computer that sends little
// at a time would run dry itself if all of it were reported at once, so for that one it is less.
size_t Server::Early() const {
  return std::min(kEarlyMs * static_cast<size_t>(play_rate_) / 1000 * kFrameBytes, most_sent_ / 2) + missing_;
}

// Tells the computer that a transfer was played, with every packet as sent.
void Server::Finish(Playback* played) {
  Playback& p = *played;
  p.finished = true;
  std::vector<uint8_t> reply;
  reply.reserve(kHeader + p.packets.size());
  Put32(&reply, kSubmitReply);
  Put32(&reply, p.sequence);
  for (int i = 0; i < 4; ++i) Put32(&reply, 0);  // device, direction, endpoint, status
  Put32(&reply, p.length);
  Put32(&reply, static_cast<uint32_t>(clock_ / kClock));  // start frame
  Put32(&reply, static_cast<uint32_t>(p.packets.size() / 16));
  reply.resize(kHeader);
  for (size_t i = 0; i < p.packets.size(); i += 16) {
    reply.insert(reply.end(), &p.packets[i], &p.packets[i] + 8);          // offset, length
    reply.insert(reply.end(), &p.packets[i + 4], &p.packets[i + 4] + 4);  // sent
    Put32(&reply, 0);
  }
  Queue(reply);
}

void Server::Pull(uint8_t* out, int frames) {
  size_t want = static_cast<size_t>(frames) * kFrameBytes;
  std::lock_guard lock(mutex_);
  if (!started_ && !playback_.empty()) {
    started_ = queued_ >= kStartMs * static_cast<size_t>(play_rate_) / 1000 * kFrameBytes || waited_ >= kStartWait;
    if (started_) play_.fewest = 1 << 30;
    waited_ += frames;
  }
  while (started_ && !playback_.empty()) {
    Playback& p = playback_.front();
    const size_t size = std::min(want, p.data.size() - p.taken);
    out = std::copy_n(p.data.begin() + static_cast<std::ptrdiff_t>(p.taken), size, out);
    p.taken += size;
    want -= size;
    queued_ -= size;
    play_.frames += size / kFrameBytes;
    if (p.taken < p.data.size()) break;
    if (!p.finished) Finish(&p);
    playback_.pop_front();
    if (!want) break;
  }
  size_t left = 0;
  for (Playback& p : playback_) {
    left += p.data.size() - p.taken;
    if (!started_ || left > Early()) break;
    if (!p.finished) Finish(&p);
  }
  if (started_) play_.fewest = std::min(play_.fewest, static_cast<int>(queued_ / kFrameBytes));
  if (want && started_) {
    started_ = false;
    ran_dry_ = true;
    waited_ = 0;
  }
  std::fill_n(out, want, uint8_t{0});
  clock_ += frames * (kClock * 1000 / play_rate_);
}

void Server::Push(Input input, const uint8_t* in, int frames) {
  std::lock_guard lock(mutex_);
  PushTo(&records_[input], in, frames);
}

void Server::Idle(bool play) {
  int frames = 0;
  {
    std::lock_guard lock(mutex_);
    for (Record& record : records_) PushTo(&record, nullptr, record.idle.Next(record.rate));
    if (play) frames = play_idle_.Next(play_rate_);
  }
  uint8_t unheard[kAudioPacket];
  if (frames) Pull(unheard, frames);
}

int Server::play_rate() {
  std::lock_guard lock(mutex_);
  return play_rate_;
}

int Server::record_rate(Input input) {
  std::lock_guard lock(mutex_);
  return records_[input].rate;
}

Server::Open Server::open() {
  std::lock_guard lock(mutex_);
  return {play_alternate_ ? play_rate_ : 0, records_[kLine].alternate ? records_[kLine].rate : 0};
}

void Server::PushTo(Record* record, const uint8_t* in, int frames) {
  if (!record->stats.recording) return;
  const size_t size = static_cast<size_t>(frames) * kFrameBytes;
  if (in) record->audio.insert(record->audio.end(), in, in + size);
  else record->audio.insert(record->audio.end(), size, uint8_t{0});
  DeliverRecording(record);
  if (record->transfers.empty() && record->audio.size() > kMaxRecorded) {
    if (!record->losing) ++record->stats.gaps;
    record->losing = true;
    record->audio.erase(record->audio.begin(), record->audio.end() - static_cast<std::ptrdiff_t>(kMaxRecorded));
  }
}

void Server::DeliverRecording(Record* record) {
  while (!record->transfers.empty() && record->audio.size() >= record->transfers.front().bytes) {
    const Recording& r = record->transfers.front();
    std::vector<uint8_t> reply;
    reply.reserve(kHeader + r.bytes + r.packets.size());
    Put32(&reply, kSubmitReply);
    Put32(&reply, r.sequence);
    for (int i = 0; i < 4; ++i) Put32(&reply, 0);  // device, direction, endpoint, status
    Put32(&reply, static_cast<uint32_t>(r.bytes));
    Put32(&reply, static_cast<uint32_t>(clock_ / kClock));  // start frame
    Put32(&reply, static_cast<uint32_t>(r.packets.size() / 16));
    reply.resize(kHeader);
    const auto end = record->audio.begin() + static_cast<std::ptrdiff_t>(r.bytes);
    reply.insert(reply.end(), record->audio.begin(), end);  // the packets' audio without the room between them
    record->audio.erase(record->audio.begin(), end);
    for (size_t i = 0; i < r.packets.size(); i += 16) {
      reply.insert(reply.end(), &r.packets[i], &r.packets[i] + 8);  // offset, length
      Put32(&reply, r.sizes[i / 16]);
      Put32(&reply, 0);
    }
    record->stats.frames += r.bytes / kFrameBytes;
    Queue(reply);
    record->transfers.pop_front();
  }
}

Server::RecordStats Server::record_stats(Input input) {
  std::lock_guard lock(mutex_);
  return records_[input].stats;
}

Server::PlayStats Server::play_stats() {
  std::lock_guard lock(mutex_);
  PlayStats s = play_;
  s.playing = started_;
  play_.fewest = 1 << 30;
  return s;
}

}  // namespace mbox2usb
