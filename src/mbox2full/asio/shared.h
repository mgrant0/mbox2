// The memory through which music programs' ASIO driver (link.h) and the program that has the Mbox 2 (src/mbox2usb/share.h) swap
// audio. Both sides count the same frames, in the Mbox 2's clock. In each turn the program adds a block of input at `position`,
// takes the block of output for the same frames, moves `position` on and sets the event. The driver puts output a fixed number of
// frames ahead, so the delay is always the same, also after either side was late.
// Several music programs can be connected. Each has a SharedClient of its own, and their outputs are mixed.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace mbox2::asio {

// The number at the end changes with the layout.
#ifndef MBOX2_SHARED_NAME  // sharetest has its own, to leave the running program alone
#define MBOX2_SHARED_NAME L"asio"
#endif
inline constexpr wchar_t kSharedMemory[] = L"Local\\Mbox2Usb-" MBOX2_SHARED_NAME L"-memory-4";
// One of each per SharedClient, with its number: the first is set at every turn, the second exists while a driver is connected there.
inline constexpr wchar_t kSharedTick[] = L"Local\\Mbox2Usb-" MBOX2_SHARED_NAME L"-tick-4-%d";
inline constexpr wchar_t kSharedClaim[] = L"Local\\Mbox2Usb-" MBOX2_SHARED_NAME L"-client-4-%d";
inline constexpr wchar_t kSharedLock[] = L"Local\\Mbox2Usb-" MBOX2_SHARED_NAME L"-lock-4";  // held by a driver while it connects
inline constexpr wchar_t kSharedRequest[] = L"Local\\Mbox2Usb-" MBOX2_SHARED_NAME L"-request-4";  // `wanted` changed

inline constexpr int kSharedClients = 8;
inline constexpr int kSharedBlock = 64;  // frames per turn
inline constexpr int kSharedFrameBytes = 6;  // stereo, 24-bit little-endian
inline constexpr int64_t kSharedRing = 16384;  // frames, a power of two

// The rate, and whether the S/PDIF input is on, in which case the Mbox 2 follows its clock.
constexpr int SharedMode(int hz, bool spdif) { return hz + (spdif ? 1 : 0); }
constexpr int ModeRate(int mode) { return mode & ~1; }
constexpr bool ModeSpdif(int mode) { return mode & 1; }

struct SharedClient {
  // Written by the driver.
  std::atomic<int32_t> wanted;    // the mode it needs, 0 when it has gone
  std::atomic<uint32_t> running;  // it is sending output
  std::atomic<int64_t> out_begin, out_end;  // the frames there is output for: set begin first, read end first
  std::atomic<uint32_t> since;    // Shared::requests when it connected
  uint32_t unused;
  // Written by the program.
  std::atomic<uint64_t> dry;      // times this output came too late
  uint8_t output[kSharedRing * kSharedFrameBytes];
};

struct Shared {
  // Written by the program.
  std::atomic<uint32_t> alive;    // the Mbox 2 is streaming
  std::atomic<uint32_t> switching;  // not alive for a moment, to change the rate
  std::atomic<int32_t> mode;      // SharedMode()
  std::atomic<uint32_t> session;  // counts the times it started
  std::atomic<int32_t> input_latency, output_latency;  // the program's own part, for blocks of kSharedBlock
  std::atomic<int64_t> position;  // frames so far; never goes back, also from one session to the next
  std::atomic<uint64_t> measured;  // Hz the Mbox 2 really runs at; 0: not known yet
  std::atomic<uint64_t> device_late, device_gaps;  // Engine::Stats late_periods, capture_gaps
  std::atomic<uint32_t> requests;  // by the drivers, counts their connections. The latest one's mode counts
  uint32_t unused;
  uint8_t spdif[kSharedRing * kSharedFrameBytes];  // only written with S/PDIF on
  uint8_t input[kSharedRing * kSharedFrameBytes];
  SharedClient clients[kSharedClients];
};
static_assert(std::atomic<int64_t>::is_always_lock_free && std::atomic<uint32_t>::is_always_lock_free);
static_assert(offsetof(SharedClient, output) == 40 && offsetof(Shared, spdif) == 64 && offsetof(Shared, clients) == 64 + 2 * kSharedRing * kSharedFrameBytes);  // the driver may be 32-bit

// Calls copy(ring bytes, offset in the block, bytes) for the one or two pieces of a block in a ring.
template <typename Copy>
void SharedPieces(uint8_t* ring, int64_t position, int64_t frames, Copy copy) {
  for (int64_t done = 0; done < frames;) {
    const int64_t at = (position + done) & (kSharedRing - 1);
    const int64_t count = frames - done < kSharedRing - at ? frames - done : kSharedRing - at;
    copy(ring + at * kSharedFrameBytes, static_cast<size_t>(done * kSharedFrameBytes), static_cast<size_t>(count * kSharedFrameBytes));
    done += count;
  }
}

}  // namespace mbox2::asio
