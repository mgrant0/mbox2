// Identity of the ASIO driver for a full-size Mbox 2 on Avid's firmware (the Mini's has its own).
#pragma once

#include <guiddef.h>

namespace mbox2::asio {

inline constexpr GUID kClsid = {0xce6e138c, 0x8c4c, 0x4ad4, {0xa9, 0x19, 0x7c, 0xc6, 0x74, 0x95, 0xc8, 0x24}};
inline constexpr wchar_t kClsidString[] = L"{CE6E138C-8C4C-4AD4-A919-7CC67495C824}";

inline constexpr wchar_t kRegistryName[] = L"Mbox 2 (Avid firmware)";  // the name DAWs list
inline constexpr char kDriverName[] = "Mbox 2";
inline constexpr long kDriverVersion = 1;

// Per-user settings and the log folder (%LOCALAPPDATA%\\Mbox2FullAsio\\driver.log). The virtual USB device, on the same
// engine, has its own.
#ifndef MBOX2_FOLDER
#define MBOX2_FOLDER L"Mbox2FullAsio"
#endif
inline constexpr wchar_t kSettingsKey[] = L"Software\\" MBOX2_FOLDER;
inline constexpr wchar_t kLogFolder[] = MBOX2_FOLDER;

}  // namespace mbox2::asio
