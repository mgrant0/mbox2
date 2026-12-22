// Test of the "Mbox 2 MIDI" ports, as another program would use them (winmm).
//   miditest list             the MIDI ports Windows has
//   miditest ports            makes the ports itself and checks both directions, without the Mbox 2
//   miditest loop SECONDS     needs the ASIO driver running and a cable from MIDI out to MIDI in: sends numbered notes
//                             and system exclusive messages and checks that all come back; prints the delay
//   miditest in|out SECONDS [notes [NAME]]   the same with another MIDI interface (NAME, default Uno) on the Mbox 2's
//                             sockets: "in" plays into the Mbox 2's MIDI in, "out" out of its MIDI out
//   miditest listen SECONDS   prints what arrives
#include <windows.h>

#include <mmsystem.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include "asio/midi_ports.h"

namespace {

using mbox2::asio::kMidiPortName;
using mbox2::asio::MidiPorts;
using Message = std::vector<uint8_t>;

struct Received {
  Message data;
  double ms;
};
bool g_notes_only = false;
const wchar_t* g_in_name = kMidiPortName;  // the ports to use, by part of their names
const wchar_t* g_out_name = kMidiPortName;
std::mutex g_lock;
std::vector<Received> g_received;
std::vector<MIDIHDR*> g_used;  // buffers to hand back, which the callback may not do itself

double NowMs() {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return static_cast<double>(c.QuadPart) * 1000 / static_cast<double>(f.QuadPart);
}

int ShortLength(uint8_t s) {
  if (s < 0xF0) return (s & 0xE0) == 0xC0 ? 2 : 3;
  return s == 0xF2 ? 3 : s == 0xF1 || s == 0xF3 ? 2 : 1;
}

void CALLBACK OnMidiIn(HMIDIIN, UINT what, DWORD_PTR, DWORD_PTR a, DWORD_PTR) {
  const double now = NowMs();
  std::lock_guard hold(g_lock);
  if (what == MIM_DATA) {
    const uint8_t b[3] = {static_cast<uint8_t>(a), static_cast<uint8_t>(a >> 8), static_cast<uint8_t>(a >> 16)};
    g_received.push_back({Message(b, b + ShortLength(b[0])), now});
  } else if (what == MIM_LONGDATA) {
    auto* h = reinterpret_cast<MIDIHDR*>(a);
    g_used.push_back(h);
    if (h->dwBytesRecorded) g_received.push_back({Message(h->lpData, h->lpData + h->dwBytesRecorded), now});
  }
}

int FindIn() {
  for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
    MIDIINCAPSW caps{};
    if (!midiInGetDevCapsW(i, &caps, sizeof caps) && wcsstr(caps.szPname, g_in_name)) return static_cast<int>(i);
  }
  return -1;
}
int FindOut() {
  for (UINT i = 0; i < midiOutGetNumDevs(); ++i) {
    MIDIOUTCAPSW caps{};
    if (!midiOutGetDevCapsW(i, &caps, sizeof caps) && wcsstr(caps.szPname, g_out_name)) return static_cast<int>(i);
  }
  return -1;
}

int List() {
  for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
    MIDIINCAPSW caps{};
    midiInGetDevCapsW(i, &caps, sizeof caps);
    printf("in  %u: %ls\n", i, caps.szPname);
  }
  for (UINT i = 0; i < midiOutGetNumDevs(); ++i) {
    MIDIOUTCAPSW caps{};
    midiOutGetDevCapsW(i, &caps, sizeof caps);
    printf("out %u: %ls\n", i, caps.szPname);
  }
  return 0;
}

struct Client {
  HMIDIIN in = nullptr;
  HMIDIOUT out = nullptr;
  char buffers[8][1024];
  MIDIHDR headers[8] = {};

  bool Open() {
    int i = -1, o = -1;
    for (int tries = 0; tries < 200 && (i < 0 || o < 0); ++tries) {  // the driver makes its port some 8 s after it is loaded
      if (tries) Sleep(100);
      i = FindIn(), o = FindOut();
    }
    printf("ports: in %d, out %d\n", i, o);
    if (i < 0 || o < 0) return false;
    const MMRESULT a = midiInOpen(&in, static_cast<UINT>(i), reinterpret_cast<DWORD_PTR>(&OnMidiIn), 0, CALLBACK_FUNCTION);
    const MMRESULT b = midiOutOpen(&out, static_cast<UINT>(o), 0, 0, CALLBACK_NULL);
    if (a || b) {
      printf("opening: in %u, out %u\n", a, b);
      return false;
    }
    for (int k = 0; k < 8; ++k) {
      headers[k].lpData = buffers[k];
      headers[k].dwBufferLength = sizeof buffers[k];
      midiInPrepareHeader(in, &headers[k], sizeof headers[k]);
      midiInAddBuffer(in, &headers[k], sizeof headers[k]);
    }
    if (midiInStart(in) != MMSYSERR_NOERROR) return false;
    Sleep(500);  // Windows may lose or hold up a message sent in the first moments after opening
    return true;
  }
  void Recycle() {
    std::vector<MIDIHDR*> used;
    {
      std::lock_guard hold(g_lock);
      used.swap(g_used);
    }
    for (MIDIHDR* h : used) midiInAddBuffer(in, h, sizeof *h);
  }
  bool Send(const Message& m) {
    if (m[0] != 0xF0) {
      DWORD v = 0;
      for (size_t k = 0; k < m.size(); ++k) v |= static_cast<DWORD>(m[k]) << (8 * k);
      return midiOutShortMsg(out, v) == MMSYSERR_NOERROR;
    }
    Message copy = m;
    MIDIHDR h{};
    h.lpData = reinterpret_cast<char*>(copy.data());
    h.dwBufferLength = h.dwBytesRecorded = static_cast<DWORD>(copy.size());
    midiOutPrepareHeader(out, &h, sizeof h);
    const bool ok = midiOutLongMsg(out, &h, sizeof h) == MMSYSERR_NOERROR;
    for (int k = 0; k < 200 && ok && !(h.dwFlags & MHDR_DONE); ++k) Sleep(1);
    midiOutUnprepareHeader(out, &h, sizeof h);
    return ok;
  }
  ~Client() {
    if (in) {
      midiInStop(in);
      midiInReset(in);
      for (auto& h : headers) midiInUnprepareHeader(in, &h, sizeof h);
      midiInClose(in);
    }
    if (out) midiOutClose(out);
  }
};

Message Numbered(int n) {
  const uint8_t low = static_cast<uint8_t>(n & 127), high = static_cast<uint8_t>(n >> 7 & 127);
  if (n % 20 == 19 && !g_notes_only) {
    Message m = {0xF0, 0x7D, high, low};
    for (int i = 0; i < 40; ++i) m.push_back(static_cast<uint8_t>((n + i) & 127));
    m.push_back(0xF7);
    return m;
  }
  if (n % 7 == 3) return {0xCF, low};
  return {static_cast<uint8_t>(n % 2 ? 0x8F : 0x9F), low, static_cast<uint8_t>(high + 1)};
}

int Compare(const std::vector<Message>& sent, const std::vector<double>& times) {
  std::lock_guard hold(g_lock);
  size_t same = 0;
  std::vector<double> delays;
  for (size_t i = 0; i < std::min(sent.size(), g_received.size()); ++i) {
    if (g_received[i].data != sent[i]) {
      printf("first difference at message %zu\n", i);
      for (size_t k = i > 2 ? i - 2 : 0; k < std::min({i + 4, sent.size(), g_received.size()}); ++k) {
        for (const Message* m : {static_cast<const Message*>(&sent[k]), static_cast<const Message*>(&g_received[k].data)}) {
          printf(m == &sent[k] ? "  sent" : "  | got");
          for (uint8_t b : *m) printf(" %02X", b);
        }
        printf("\n");
      }
      break;
    }
    ++same;
    delays.push_back(g_received[i].ms - times[i]);
  }
  std::sort(delays.begin(), delays.end());
  printf("sent %zu, received %zu, identical in order %zu\n", sent.size(), g_received.size(), same);
  if (!delays.empty()) {
    printf("delay ms: median %.2f, 95%% %.2f, max %.2f\n", delays[delays.size() / 2], delays[delays.size() * 95 / 100], delays.back());
  }
  return same == sent.size() && g_received.size() == sent.size() ? 0 : 1;
}

int Exchange(double seconds, MidiPorts* echo) {
  Client client;
  if (!client.Open()) return 1;
  std::vector<Message> sent;
  std::vector<double> times;
  int slow = 0, slow_notes = 0;
  double slowest = 0;
  const double end = NowMs() + seconds * 1000;
  for (int n = 0; NowMs() < end; ++n) {
    sent.push_back(Numbered(n));
    times.push_back(NowMs());
    if (!client.Send(sent.back())) printf("send %d failed\n", n);
    const double took = NowMs() - times.back();
    if (took > 20) printf("  %.1f ms at %.2f s\n", took, (times.back() - times.front()) / 1000);
    if (took > 20) ++slow, slow_notes += sent.back()[0] != 0xF0;
    slowest = std::max(slowest, took);
    const double next = times.back() + (sent.back().size() > 3 ? 25 : 5);  // below MIDI's 3125 bytes/s
    while (NowMs() < next) {
      client.Recycle();
      if (echo) {
        uint8_t bytes[64];
        const size_t size = echo->TakeOutgoing(bytes, sizeof bytes);
        if (size) echo->PutIncoming(bytes, size);
      }
      Sleep(1);
    }
  }
  Sleep(300);
  printf("sending took over 20 ms %d times (%d of them short messages), at most %.1f ms\n", slow, slow_notes, slowest);
  return Compare(sent, times);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  const std::wstring command = argc > 1 ? argv[1] : L"";
  const double seconds = argc > 2 ? _wtof(argv[2]) : 3;
  g_notes_only = argc > 3 && !wcscmp(argv[3], L"notes");
  timeBeginPeriod(1);
  if (command == L"list") return List();
  if (command == L"in" || command == L"out") {
    (command == L"in" ? g_out_name : g_in_name) = argc > 4 ? argv[4] : L"Uno";
    return Exchange(seconds, nullptr);
  }
  if (command == L"loop") return Exchange(seconds, nullptr);
  if (command == L"ports") {
    MidiPorts ports;
    std::string error;
    if (!ports.Open(&error)) {
      printf("%s\n", error.c_str());
      return 1;
    }
    ports.Attach(true);
    return Exchange(seconds, &ports);
  }
  if (command == L"listen") {
    Client client;
    if (!client.Open()) return 1;
    size_t shown = 0;
    for (const double end = NowMs() + seconds * 1000; NowMs() < end; Sleep(20)) {
      client.Recycle();
      std::lock_guard hold(g_lock);
      for (; shown < g_received.size(); ++shown) {
        for (uint8_t b : g_received[shown].data) printf("%02X ", b);
        printf("\n");
      }
    }
    printf("%zu messages\n", shown);
    return 0;
  }
  printf("miditest list | ports [SECONDS [notes]] | loop|in|out [SECONDS [notes]] | listen [SECONDS]\n");
  return 2;
}
