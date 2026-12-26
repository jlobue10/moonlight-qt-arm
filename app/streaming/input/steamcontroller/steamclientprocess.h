// SPDX-License-Identifier: GPL-3.0-or-later
// Whether a Steam client is running on this PC (Windows only; false elsewhere). Steam records
// its process id under HKCU\Software\Valve\Steam\ActiveProcess while it runs and leaves the
// last one behind when it exits, so the process is checked as well. Used for the warning that a
// running Steam drives the Steam Controller (2026) next to the direct driver; the check follows
// RamazanKara's Nightjar desktop client (GPL-3.0-only, desktop-media/src/gamepad.rs,
// local_steam_running). Kept out of steamcontrollercoexist.h because it needs <windows.h>.
#pragma once

#ifdef _WIN32
#include <windows.h>
#endif

namespace SteamController {

inline bool steamClientRunning()
{
#ifdef _WIN32
    DWORD pid = 0;
    DWORD size = sizeof(pid);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"pid",
                     RRF_RT_REG_DWORD, nullptr, &pid, &size) != ERROR_SUCCESS
            || size != sizeof(pid) || pid == 0) {
        return false;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return false;
    }
    DWORD exitCode = 0;
    const bool known = GetExitCodeProcess(process, &exitCode) != 0;
    CloseHandle(process);
    return known && exitCode == STILL_ACTIVE;
#else
    return false;
#endif
}

} // namespace SteamController
