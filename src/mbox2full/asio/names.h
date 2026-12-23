// Identity of the ASIO driver for a full-size Mbox 2 on Avid's firmware (the Mini's has its own).
#pragma once

#include <guiddef.h>

namespace mbox2::asio {

inline constexpr GUID kClsid = {0xce6e138c, 0x8c4c, 0x4ad4, {0xa9, 0x19, 0x7c, 0xc6, 0x74, 0x95, 0xc8, 0x24}};
inline constexpr wchar_t kClsidString[] = L"{CE6E138C-8C4C-4AD4-A919-7CC67495C824}";

inline constexpr wchar_t kRegistryName[] = L"Mbox 2";  // the name DAWs list
inline constexpr char kDriverName[] = "Mbox 2";
inline constexpr long kDriverVersion = 1;

// Per-user settings and the log folder (%LOCALAPPDATA%\\Mbox2Usb\\driver.log), the same for the driver and the program.
inline constexpr wchar_t kSettingsKey[] = L"Software\\Mbox2Usb";
inline constexpr wchar_t kLogFolder[] = L"Mbox2Usb";

}  // namespace mbox2::asio
