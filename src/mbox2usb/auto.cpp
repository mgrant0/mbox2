#include "auto.h"

// clang-format off
#include <windows.h>
#include <cfgmgr32.h>
#include <powrprof.h>
#include <setupapi.h>
// clang-format on

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "asio/log.h"
#include "bridge.h"
#include "device.h"
#include "mbox2probe/usb.h"
#include "server.h"

namespace mbox2usb {
static bool Present(const wchar_t* start);

namespace {
using mbox2::asio::Log;

constexpr wchar_t kStopEvent[] = L"Local\\Mbox2Usb-stop", kRunning[] = L"Local\\Mbox2Usb-running";
constexpr wchar_t kSocketTask[] = L"Mbox 2 Open Driver socket";  // setup.iss
constexpr wchar_t kMbox[] = L"vid_0dba&pid_3000", kVirtual[] = L"VID_1209&PID_0003";
constexpr DWORD kLookEvery = 15000;  // only if Windows doesn't give notice of USB devices
constexpr DWORD kSettle = 1000;      // a notice can come a moment before the device is ready (or gone), so look again after it,
constexpr int kSettleLooks = 3;      // this many times
constexpr DWORD kRetry = 5000, kRetryMax = 60000,  // twice as long after each failure
                kToolTimeout = 20000;
constexpr DWORD kSocketWait = 60000;  // for the task to set up a USB socket
constexpr DWORD kAppear = 15000;      // for Windows to add the virtual Mbox 2; it takes less than a second, except while the computer starts
constexpr DWORD kAppearAgain = 3000;  // the same for a placeholder
constexpr size_t kPlaceholders = 3;
constexpr DWORD kSuspendWait = 1800;  // Windows allows about 2 s before it sleeps anyway

// The Mbox 2 with its driver running, and any USB device at all (to tell about a socket that isn't set up).
constexpr GUID kVBoxUsbInterface = {0x00873fdf, 0xcafe, 0x80ee, {0xaa, 0x5e, 0x00, 0xc0, 0x4f, 0xb1, 0x72, 0x0b}};
constexpr GUID kUsbDeviceInterface = {0xa5dcbf10, 0x6530, 0x11d2, {0x90, 0x1f, 0x00, 0xc0, 0x4f, 0xb9, 0x51, 0xed}};

HANDLE g_stop, g_wake, g_idle;  // stop asked for; something changed, look again; nothing is plugged in
HANDLE g_ended;                 // the Mbox 2 or the virtual one is gone
std::atomic<bool> g_suspended{false};

// Unplugs before the computer sleeps, so no driver has to survive that with a stream running.
ULONG CALLBACK OnPower(void*, ULONG type, void*) {
  if (type == PBT_APMSUSPEND) {
    g_suspended = true;
    SetEvent(g_wake);
    WaitForSingleObject(g_idle, kSuspendWait);
  } else if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND) {
    g_suspended = false;
    SetEvent(g_wake);
  }
  return ERROR_SUCCESS;
}

// Only for the real Mbox 2: the virtual one comes and goes with every try to connect, which would start the next try at once.
DWORD CALLBACK OnDevice(HCMNOTIFICATION, void*, CM_NOTIFY_ACTION action, CM_NOTIFY_EVENT_DATA* data, DWORD) {
  if (action != CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL && action != CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL) return ERROR_SUCCESS;
  std::wstring link = data->u.DeviceInterface.SymbolicLink;
  for (wchar_t& c : link) c = static_cast<wchar_t>(towlower(c));
  if (link.find(kMbox) != std::wstring::npos) SetEvent(g_wake);
  return ERROR_SUCCESS;
}

HCMNOTIFICATION Watch(const GUID& device_interface) {
  CM_NOTIFY_FILTER filter{};
  filter.cbSize = sizeof filter;
  filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
  filter.u.DeviceInterface.ClassGuid = device_interface;
  HCMNOTIFICATION notification = nullptr;
  if (CM_Register_Notification(&filter, nullptr, OnDevice, &notification) != CR_SUCCESS) Log("no notice of USB devices available");
  return notification;
}

std::wstring Folder(const wchar_t* variable) {
  wchar_t folder[MAX_PATH] = L"";
  GetEnvironmentVariableW(variable, folder, MAX_PATH);
  return folder;
}

// Runs a command-line program without a window. Returns its exit code, or -1.
int RunTool(const std::wstring& exe, const std::wstring& arguments, std::string* output) {
  const std::string name = std::filesystem::path(exe).filename().string();
  if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
    *output = name + " isn't installed";
    return -1;
  }
  SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
  HANDLE read = nullptr, write = nullptr;
  if (!CreatePipe(&read, &write, &inherit, 0)) return -1;
  SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW start{};
  start.cb = sizeof start;
  start.dwFlags = STARTF_USESTDHANDLES;
  start.hStdOutput = start.hStdError = write;
  PROCESS_INFORMATION process{};
  std::wstring line = L"\"" + exe + L"\" " + arguments;
  const BOOL ok = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process);
  CloseHandle(write);
  DWORD code = static_cast<DWORD>(-1);
  if (ok) {
    // Its few lines fit in the pipe, so it can't block on them.
    if (WaitForSingleObject(process.hProcess, kToolTimeout) == WAIT_OBJECT_0) {
      GetExitCodeProcess(process.hProcess, &code);
      char text[512];
      DWORD available = 0, got = 0;
      while (PeekNamedPipe(read, nullptr, 0, nullptr, &available, nullptr) && available && ReadFile(read, text, sizeof text, &got, nullptr) && got) output->append(text, got);
      while (!output->empty() && static_cast<unsigned char>(output->back()) <= ' ') output->pop_back();
    } else {
      TerminateProcess(process.hProcess, 1);
      *output = name + " didn't answer";
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
  } else {
    *output = name + " didn't start";
  }
  CloseHandle(read);
  return static_cast<int>(code);
}

int Usbip(const std::wstring& arguments, std::string* output) { return RunTool(Folder(L"ProgramFiles") + L"\\USBip\\usbip.exe", arguments, output); }

bool HasOurDriver(const probe::DeviceState& state) { return !_stricmp(state.service.c_str(), "VBoxUSB"); }

enum class Woken { kStop, kChange, kTime };

Woken Pause(DWORD ms) {
  const HANDLE events[] = {g_stop, g_wake};
  const DWORD event = WaitForMultipleObjects(2, events, FALSE, ms);
  return event == WAIT_OBJECT_0 ? Woken::kStop : event == WAIT_OBJECT_0 + 1 ? Woken::kChange : Woken::kTime;
}

// Logs what is being waited for, once per change.
void Say(const std::string& what) {
  static std::string last;
  if (what != last) Log("%s", what.c_str());
  last = what;
}

bool Attach(int port, std::string* text, int* code) {
  // low-latency: usbip-win2 0.9.8.1 can crash Windows in its default mode (its issue 209).
  *code = Usbip(L"-t " + std::to_wstring(port) + L" attach -r 127.0.0.1 -b 1-1 --once --receive-mode low-latency --terse", text);
  return *code == 0;
}

// The driver's own way of unplugging first; closing the connection does it as well, if less politely.
void Detach(Server* server, int hub_port) {
  std::string text;
  if (server->attached() && hub_port > 0) {
    if (Usbip(L"detach -p " + std::to_wstring(hub_port), &text)) Log("detach: %s", text.c_str());
    for (int i = 0; i < 50 && server->attached(); ++i) Sleep(10);
  }
  server->Stop();
}

// A virtual device that is unplugged while Windows is still reading it, as happened at a start of the computer, can leave a dead one behind
// on its port of the virtual hub: Windows then doesn't see whatever is plugged in there, until the next start. Restarting the virtual hub
// makes it worse. usbip always takes the first free port, so a device nobody sees is kept on the blocked one, and the Mbox 2 gets the next.
struct Placeholder {
  Server server;
  int hub_port = 0;
  ~Placeholder() { Detach(&server, hub_port); }
};
std::vector<std::unique_ptr<Placeholder>> g_placeholders;

void Unplugged() {  // call it with nothing but placeholders plugged in
  if (g_suspended || WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0) g_placeholders.clear();
  if (g_placeholders.empty()) SetEvent(g_idle);
}

void AddPlaceholder(int port) {
  if (g_placeholders.size() >= kPlaceholders) {
    Say("waiting: Windows doesn't add the virtual Mbox 2. Restart the computer.");
    return;
  }
  auto holder = std::make_unique<Placeholder>();
  std::string text;
  int code = 0;
  ResetEvent(g_idle);
  if (!holder->server.Start(static_cast<uint16_t>(port + 1 + g_placeholders.size()), [](const uint8_t*, size_t) { return true; }, [](const std::string&) {}, &text) ||
      !Attach(port + 1 + static_cast<int>(g_placeholders.size()), &text, &code)) {
    Log("no placeholder: %s", text.c_str());
    return;
  }
  holder->hub_port = std::atoi(text.c_str());
  const ULONGLONG start = GetTickCount64();
  bool works = false;
  while (!(works = Present(kVirtual)) && !g_suspended && GetTickCount64() - start < kAppearAgain && WaitForSingleObject(g_stop, 100) == WAIT_TIMEOUT) {}
  if (works) {
    Log("virtual port %d works again", holder->hub_port);
    return;
  }
  Log("virtual port %d is blocked; using the next one", holder->hub_port);
  g_placeholders.push_back(std::move(holder));
}

// From finding the Mbox 2 to losing it. False if Windows didn't get the virtual one; `blocked` if usbip had said it was plugged in.
bool Session(const AutoOptions& options, bool* blocked) {
  Server server;
  Bridge bridge(&server);
  std::string error;
  ResetEvent(g_ended);
  server.set_on_detach([] { SetEvent(g_ended); });
  bridge.set_on_lost([] { SetEvent(g_ended); });
  Server::OnOut on_out = [&bridge](const uint8_t* packets, size_t size) { return bridge.ToMbox(packets, size); };
  if (options.loopback) {
    on_out = [&server](const uint8_t* packets, size_t size) {
      server.Send(packets, size);
      return true;
    };
  } else if (!bridge.Start(&error)) {
    Say("waiting: " + error);
    return false;
  }
  if (!server.Start(static_cast<uint16_t>(options.port), on_out, [](const std::string& line) { Log("%s", line.c_str()); }, &error)) {
    Say("waiting: " + error);
    return false;
  }
  std::atomic<bool> clock_stop{false};
  std::thread clock;
  if (options.loopback) {  // silence at about the right speed
    clock = std::thread([&] {
      const ULONGLONG start = GetTickCount64();
      for (ULONGLONG n = 0; !clock_stop; Sleep(1)) {
        for (; n < GetTickCount64() - start; ++n) server.Idle(true);
      }
    });
  }
  ResetEvent(g_idle);
  std::string text;
  int code = 0;
  const bool plugged = Attach(options.port, &text, &code) && server.attached();
  const int hub_port = std::atoi(text.c_str());
  // While Windows starts, usbip can say it's plugged in and Windows still doesn't add it, not even later.
  bool added = false;
  if (plugged) {
    Say("connected, virtual port " + text);
    const ULONGLONG start = GetTickCount64();
    const char* why = nullptr;
    while (!why) {
      const HANDLE events[] = {g_stop, g_wake, g_ended};
      const DWORD event = WaitForMultipleObjects(3, events, FALSE, options.drop_seconds || !added ? 200 : INFINITE);
      added = added || Present(kVirtual);
      if (event == WAIT_OBJECT_0) why = "asked to stop";
      else if (g_suspended) why = "the computer goes to sleep";
      else if (!options.loopback && (!bridge.running() || (event == WAIT_OBJECT_0 + 1 && !probe::FindDevice().present))) why = "the Mbox 2 is gone";
      else if (!server.attached()) why = "unplugged by another program";
      else if (!added && GetTickCount64() - start > kAppear) why = "Windows didn't add it", *blocked = true;
      else if (options.drop_seconds && GetTickCount64() - start > options.drop_seconds * 1000ull) why = "test: the Mbox 2 is gone";
    }
    const auto play = server.play_stats();
    const auto record = server.record_stats(Server::kLine), spdif = server.record_stats(Server::kSpdif);
    Say(std::string("disconnecting: ") + why);
    Log("played %llu frames, %llu gaps; recorded %llu frames, %llu gaps, from S/PDIF %llu and %llu", play.frames, play.gaps, record.frames, record.gaps, spdif.frames, spdif.gaps);
    if (play.least < 1 << 30) Log("Windows' sound came late but in time %llu times, at worst with %d frames left; it stayed short %llu times", play.close, play.least, play.refills);
  } else {
    Say("waiting: usbip.exe: " + (text.empty() ? "error " + std::to_string(code) : text));
  }
  Detach(&server, hub_port);  // before the bridge it calls
  Unplugged();
  clock_stop = true;
  if (clock.joinable()) clock.join();
  bridge.Stop();
  return plugged && added;
}
}  // namespace

int RunAuto(const AutoOptions& options) {
  const HANDLE running = CreateMutexW(nullptr, FALSE, kRunning);
  if (!running || GetLastError() == ERROR_ALREADY_EXISTS) {
    Log("already running");
    return 1;
  }
  g_stop = CreateEventW(nullptr, TRUE, FALSE, kStopEvent);
  g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_idle = CreateEventW(nullptr, TRUE, TRUE, nullptr);
  g_ended = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  // Without a window Windows 11 may otherwise treat this as unimportant: slower cores and coarser timers.
  PROCESS_POWER_THROTTLING_STATE full{PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
  if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &full, sizeof full)) {  // Windows 10 doesn't know the second one
    full.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &full, sizeof full);
  }
  DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS subscribe{OnPower, nullptr};
  HPOWERNOTIFY power = nullptr;
  if (PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, &subscribe, &power)) Log("no notice of sleep available");
  const HCMNOTIFICATION watches[] = {Watch(kVBoxUsbInterface), Watch(kUsbDeviceInterface)};
  Log("started");
  const DWORD idle = watches[0] && watches[1] ? INFINITE : kLookEvery;
  DWORD wait = 0, retry = kRetry;
  int looks = kSettleLooks;
  std::string asked;       // the socket the task was last started for, until the Mbox 2 is unplugged
  ULONGLONG asked_at = 0;
  for (Woken woken; (woken = Pause(wait)) != Woken::kStop;) {
    if (woken == Woken::kChange) looks = kSettleLooks;
    wait = looks > 0 ? kSettle : idle;
    --looks;
    if (g_suspended) {
      Unplugged();
      Say("sleeping");
      continue;
    }
    if (!options.loopback) {
      const probe::DeviceState state = probe::FindDevice();
      if (!state.present) {
        Say("waiting for the Mbox 2 to be plugged in");
        asked.clear();
        retry = kRetry;
        continue;
      }
      if (HasOurDriver(state) && state.problem) {
        Say("waiting: the Mbox 2's USB driver didn't start (code " + std::to_string(state.problem) + "). If this lasts, unplug the Mbox 2 and plug it in again.");
        continue;
      }
      if (!HasOurDriver(state)) {
        if (asked != state.instance) {  // once: if it fails, another try would most likely too
          asked = state.instance;
          asked_at = GetTickCount64();
          Say("the Mbox 2 is in another USB socket; setting it up");
          std::string text;
          if (RunTool(Folder(L"SystemRoot") + L"\\System32\\schtasks.exe", std::wstring(L"/Run /TN \"") + kSocketTask + L"\"", &text)) {
            Log("the task didn't start: %s", text.c_str());
            asked_at = 0;
          }
        }
        const ULONGLONG since = GetTickCount64() - asked_at;
        if (asked_at && since < kSocketWait) wait = std::min(wait, static_cast<DWORD>(kSocketWait - since));  // its driver starting wakes this
        else Say("waiting: this USB socket couldn't be set up. Unplug the Mbox 2, wait 10 seconds and plug it in again. If that doesn't help, run the installer again.");
        continue;
      }
    }
    looks = kSettleLooks;
    bool blocked = false;
    if (Session(options, &blocked)) {
      wait = retry = kRetry;
    } else if (blocked && g_placeholders.size() < kPlaceholders) {
      AddPlaceholder(options.port);
      Unplugged();
      wait = kSettle;
    } else {
      if (blocked) AddPlaceholder(options.port);  // says what to do
      wait = retry;
      retry = std::min(retry * 2, kRetryMax);
    }
  }
  g_placeholders.clear();
  Log("stopped");
  for (const HCMNOTIFICATION watch : watches) {
    if (watch) CM_Unregister_Notification(watch);
  }
  if (power) PowerUnregisterSuspendResumeNotification(power);
  CloseHandle(running);
  return 0;
}

int RepairDriver() {
  bool monitor = false;
  if (const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
    for (int i = 0; i < 480 && !monitor; ++i) {  // 2 minutes
      if (i) Sleep(250);
      if (const SC_HANDLE service = OpenServiceW(manager, L"VBoxUSBMon", SERVICE_QUERY_STATUS)) {
        SERVICE_STATUS status{};
        monitor = QueryServiceStatus(service, &status) && status.dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(service);
      }
    }
    CloseServiceHandle(manager);
  }
  if (!monitor) {
    Log("repair: VBoxUSBMon isn't running");
    return 1;
  }
  for (int attempt = 0; attempt < 5; ++attempt) {
    const probe::DeviceState state = probe::FindDevice();
    if (!state.present || !HasOurDriver(state) || !state.problem) {
      Log("repair: %s", attempt ? "the driver runs now" : "nothing to do");
      return 0;
    }
    Log("repair: starting the driver again (code %lu)", state.problem);
    const HDEVINFO set = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof device;
    SP_PROPCHANGE_PARAMS change{{sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE}, DICS_PROPCHANGE, DICS_FLAG_CONFIGSPECIFIC, 0};
    if (!SetupDiOpenDeviceInfoA(set, state.instance.c_str(), nullptr, 0, &device) ||
        !SetupDiSetClassInstallParamsW(set, &device, &change.ClassInstallHeader, sizeof change) || !SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, &device)) {
      Log("repair: %s", probe::Win32Text(GetLastError()).c_str());
    }
    SetupDiDestroyDeviceInfoList(set);
    Sleep(1000);
  }
  const bool ok = !probe::FindDevice().problem;
  Log("repair: %s", ok ? "the driver runs now" : "the driver still doesn't run");
  return ok ? 0 : 2;
}

int SetUpSocket() {
  probe::DeviceState state = probe::FindDevice();
  if (!state.present || HasOurDriver(state)) {
    Log("socket: nothing to do");
    return 0;
  }
  std::string text;
  const int code = RunTool(Folder(L"ProgramFiles") + L"\\usbipd-win\\usbipd.exe", L"bind --force --hardware-id 0dba:3000", &text);
  if (code || !text.empty()) Log("socket: usbipd: %d %s", code, text.c_str());
  for (int i = 0; i < 20 && !(HasOurDriver(state) && !state.problem); ++i) {
    Sleep(500);
    state = probe::FindDevice();
  }
  const bool ok = HasOurDriver(state) && !state.problem;
  Log("socket: %s %s", state.instance.c_str(), ok ? "is set up" : "isn't set up");
  return ok ? 0 : 1;
}

// Whether a USB device is plugged in whose ID starts with this.
static bool Present(const wchar_t* start) {
  constexpr ULONG kFilter = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
  ULONG size = 0;
  if (CM_Get_Device_ID_List_SizeW(&size, L"USB", kFilter) != CR_SUCCESS || !size) return false;
  std::vector<wchar_t> ids(size);
  if (CM_Get_Device_ID_ListW(L"USB", ids.data(), size, kFilter) != CR_SUCCESS) return false;
  const std::wstring wanted = std::wstring(L"USB\\") + start;
  for (const wchar_t* id = ids.data(); *id; id += wcslen(id) + 1) {
    if (!_wcsnicmp(id, wanted.c_str(), wanted.size())) return true;
  }
  return false;
}

int DriverStatus() {
  const probe::DeviceState state = probe::FindDevice();
  if (state.present) return HasOurDriver(state) ? 0 : 2;
  return Present(L"VID_0DBA&") ? 3 : Present(L"VID_0000&") ? 4 : 1;
}

int VirtualPresent() { return Present(kVirtual) ? 0 : 1; }

int StopAuto() {
  const HANDLE stop = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopEvent);
  if (!stop) return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : 1;
  SetEvent(stop);
  CloseHandle(stop);
  for (int i = 0; i < 150; ++i) {
    const HANDLE running = OpenMutexW(SYNCHRONIZE, FALSE, kRunning);
    if (!running) return 0;
    CloseHandle(running);
    Sleep(100);
  }
  return 1;
}

}  // namespace mbox2usb
