// Looks after everything by itself (Windows): waits for the Mbox 2, plugs the virtual device in through usbip-win2, and does
// so again after unplugging or sleep. The installed program runs this from sign-in on.
#pragma once

namespace mbox2usb {

struct AutoOptions {
  int port = 3241;
  bool loopback = false;  // no Mbox 2: for tests
  int drop_seconds = 0;   // for tests: behave as if the Mbox 2 was unplugged after this long, every time
};
// Runs until StopAuto(), possibly from another process. Writes to %LOCALAPPDATA%\Mbox2Usb\driver.log.
int RunAuto(const AutoOptions& options);
int StopAuto();  // 0 once it has ended or if none was running

}  // namespace mbox2usb
