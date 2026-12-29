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
// At Windows' start VBoxUSB is loaded before the driver it needs, VBoxUSBMon, and fails if the Mbox 2 is plugged in. This waits
// for VBoxUSBMon, which usbipd's service starts, and starts the Mbox 2's driver again. Needs administrator rights; the installer
// has it run at every start. 0 if the driver runs or there is no Mbox 2.
int RepairDriver();
// Windows ties a USB driver to the socket, because the Mbox 2 has no serial number. This gives the Mbox 2 the VirtualBox USB driver in
// the socket it is in now. Needs administrator rights: the installer makes a task for it that RunAuto() may start. 0 if it has the driver
// or there is no Mbox 2.
int SetUpSocket();
// For the installer, as exit codes.
int DriverStatus();     // 0: the Mbox 2 has the VirtualBox USB driver; 1: no Mbox 2; 2: it has another driver; 3: no Mbox 2, but
                        // another Digidesign device; 4: no Mbox 2, but a USB device that Windows can't identify
int VirtualPresent();   // 0: Windows has the virtual device

}  // namespace mbox2usb
