// SPDX-License-Identifier: GPL-3.0-or-later
// Living alongside a Steam client on the same PC as Moonlight. Steam Input drives the Steam
// Controller (2026) too: under Gamescope (Steam Deck / SteamOS Game Mode) and for anything
// launched from Steam it owns the controller and hands applications a "Steam Virtual Gamepad"
// (28de:11ff) instead, so a raw HID driver next to it fights it for reports and settings and the
// controller shows up twice. The decisions are here, free of SDL and Qt, so
// tests/steamcontroller covers them; the SDL glue is in input.cpp and gamepad.cpp.
//
// The rules follow RamazanKara's Nightjar desktop client (GPL-3.0-only),
// client/protocol/desktop-media/src/gamepad.rs and handheld.rs: Gamescope and Steam launch
// detection, the override variable, SDL's Steam hidapi hint and the duplicate virtual pad.
#pragma once

#include "steamcontrollerplatform.h"
#include "steamcontrollerprotocol.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace SteamController {

// Steam Input's virtual gamepad as SDL's joystick GUID names it.
constexpr uint16_t PRODUCT_STEAM_VIRTUAL_GAMEPAD = 0x11FF;

// MOONLIGHT_SC26_HID=1 starts the direct driver although Steam Input owns the controller here;
// =0 keeps it off for this run. Anything else leaves the decision to the environment. The
// "Steam Controller (2026) direct driver" preference stays the master switch.
constexpr const char* DIRECT_HID_ENV = "MOONLIGHT_SC26_HID";

// The environment variables the decision reads (null: not set).
struct SteamClientEnvironment {
    const char* xdgCurrentDesktop = nullptr;         // XDG_CURRENT_DESKTOP
    const char* gamescopeWaylandDisplay = nullptr;   // GAMESCOPE_WAYLAND_DISPLAY
    const char* waylandDisplay = nullptr;            // WAYLAND_DISPLAY
    const char* steamAppId = nullptr;                // SteamAppId
    const char* steamGameId = nullptr;               // SteamGameId
    const char* enableSteamInput = nullptr;          // ENABLE_STEAM_INPUT
    const char* directHid = nullptr;                 // MOONLIGHT_SC26_HID
    const char* allowSteamVirtualGamepad = nullptr;  // SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD
};

inline SteamClientEnvironment readSteamClientEnvironment()
{
    SteamClientEnvironment env;
    env.xdgCurrentDesktop = std::getenv("XDG_CURRENT_DESKTOP");
    env.gamescopeWaylandDisplay = std::getenv("GAMESCOPE_WAYLAND_DISPLAY");
    env.waylandDisplay = std::getenv("WAYLAND_DISPLAY");
    env.steamAppId = std::getenv("SteamAppId");
    env.steamGameId = std::getenv("SteamGameId");
    env.enableSteamInput = std::getenv("ENABLE_STEAM_INPUT");
    env.directHid = std::getenv(DIRECT_HID_ENV);
    env.allowSteamVirtualGamepad = std::getenv("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD");
    return env;
}

namespace CoexistDetail {

// The value without leading and trailing blanks; empty for null.
inline std::string trimmed(const char* value)
{
    if (value == nullptr) return std::string();
    const char* end = value + strlen(value);
    while (value < end && (*value == ' ' || *value == '\t')) value++;
    while (end > value && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;
    return std::string(value, end);
}

inline bool equalsIgnoreCase(const std::string& a, const char* b)
{
    size_t n = strlen(b);
    if (a.size() != n) return false;
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

// Exactly a Gamescope socket name, as a path's file name too: "gamescope-<digits>".
// "gamescope-0-ei" (the libei socket) and "wayland-0" are not.
inline bool isGamescopeDisplayName(const char* display)
{
    if (display == nullptr) return false;
    const char* slash = strrchr(display, '/');
    const char* base = slash ? slash + 1 : display;
    const char prefix[] = "gamescope-";
    if (strncmp(base, prefix, sizeof(prefix) - 1) != 0) return false;
    const char* index = base + sizeof(prefix) - 1;
    if (*index == '\0') return false;
    for (; *index != '\0'; index++) {
        if (*index < '0' || *index > '9') return false;
    }
    return true;
}

}

// Whether this process runs inside Gamescope: "gamescope" among the colon-separated names of
// XDG_CURRENT_DESKTOP, a GAMESCOPE_WAYLAND_DISPLAY, or a WAYLAND_DISPLAY that is a Gamescope socket.
inline bool runningUnderGamescope(const SteamClientEnvironment& env)
{
    if (env.xdgCurrentDesktop != nullptr) {
        const std::string desktop = env.xdgCurrentDesktop;
        size_t start = 0;
        for (;;) {
            const size_t colon = desktop.find(':', start);
            const std::string name = desktop.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
            if (CoexistDetail::equalsIgnoreCase(CoexistDetail::trimmed(name.c_str()), "gamescope")) return true;
            if (colon == std::string::npos) break;
            start = colon + 1;
        }
    }
    if (env.gamescopeWaylandDisplay != nullptr && env.gamescopeWaylandDisplay[0] != '\0') return true;
    return CoexistDetail::isGamescopeDisplayName(env.waylandDisplay);
}

// Whether Steam started this process: it then exports SteamAppId / SteamGameId (a non-Steam
// shortcut has only the latter), or ENABLE_STEAM_INPUT. Empty and "0" count as not set.
inline bool launchedFromSteam(const SteamClientEnvironment& env)
{
    auto active = [](const char* value) {
        const std::string v = CoexistDetail::trimmed(value);
        return !v.empty() && v != "0";
    };
    return active(env.steamAppId) || active(env.steamGameId) || active(env.enableSteamInput);
}

struct DirectDriverPlan {
    enum Reason {
        PreferenceOff,   // the user's preference (or --no-steam-controller): nothing changes
        NoSteam,         // nothing says Steam Input owns the controller: the driver starts
        ForcedOn,        // MOONLIGHT_SC26_HID=1
        ForcedOff,       // MOONLIGHT_SC26_HID=0
        Gamescope,       // Steam Deck / SteamOS Game Mode
        SteamLaunch,     // Moonlight was launched from Steam
    };
    bool start = false;                  // open the controller's vendor HID collection ourselves
    bool steamOwnsController = false;    // Gamescope or a Steam launch: Steam Input drives the controller
    // SDL_HINT_JOYSTICK_HIDAPI_STEAM=0 for the stream. With the driver running, SDL's own
    // hidapi driver would race it for the same device; with Steam Input in charge it would open
    // the physical controller as a second pad next to the Steam Virtual Gamepad.
    bool disableSdlSteamHidapi = false;
    Reason reason = PreferenceOff;
};

// Whether the direct driver may start. Gamescope only counts on Linux; a Steam launch counts
// everywhere (Steam Input wraps the controller on Windows and macOS as well).
inline DirectDriverPlan planDirectDriver(bool preferenceOn, ClientPlatform platform, const SteamClientEnvironment& env)
{
    DirectDriverPlan plan;
    if (!preferenceOn) {
        return plan;
    }
    const bool gamescope = platform == ClientPlatform::Linux && runningUnderGamescope(env);
    const bool steamLaunch = launchedFromSteam(env);
    plan.steamOwnsController = gamescope || steamLaunch;

    const std::string forced = CoexistDetail::trimmed(env.directHid);
    if (forced == "1") {
        plan.start = true;
        plan.reason = DirectDriverPlan::ForcedOn;
    }
    else if (forced == "0") {
        plan.reason = DirectDriverPlan::ForcedOff;
    }
    else if (gamescope) {
        plan.reason = DirectDriverPlan::Gamescope;
    }
    else if (steamLaunch) {
        plan.reason = DirectDriverPlan::SteamLaunch;
    }
    else {
        plan.start = true;
        plan.reason = DirectDriverPlan::NoSteam;
    }

    // A user who told SDL not to use the Steam Virtual Gamepad wants the physical device from SDL.
    const bool allowVirtual = CoexistDetail::trimmed(env.allowSteamVirtualGamepad) != "0";
    plan.disableSdlSteamHidapi = plan.start || (plan.steamOwnsController && allowVirtual);
    return plan;
}

// The one log line for a plan that is not the plain case: why the driver stays off and how to
// force it, or that it was forced. Empty when there is nothing to say.
inline std::string describeDirectDriverPlan(const DirectDriverPlan& plan)
{
    const std::string head = "Steam Controller (2026) direct driver ";
    const std::string force = std::string("; set ") + DIRECT_HID_ENV + "=1 to start the direct driver anyway";
    switch (plan.reason) {
    case DirectDriverPlan::Gamescope:
        return head + "not started: running under Gamescope (Steam Deck / SteamOS Game Mode), where Steam Input owns the controller "
               "and it reaches Moonlight as Steam's virtual gamepad" + force;
    case DirectDriverPlan::SteamLaunch:
        return head + "not started: Moonlight was launched from Steam (SteamAppId / SteamGameId / ENABLE_STEAM_INPUT is set), "
               "so Steam Input owns the controller and it reaches Moonlight as Steam's virtual gamepad" + force;
    case DirectDriverPlan::ForcedOff:
        return head + "not started: " + DIRECT_HID_ENV + "=0";
    case DirectDriverPlan::ForcedOn:
        if (plan.steamOwnsController) {
            return head + "started because of " + DIRECT_HID_ENV + "=1 although Steam Input owns the controller here "
                   "(Gamescope or a launch from Steam); turn Steam Input off for Moonlight in Steam or expect double input";
        }
        return std::string();
    default:
        return std::string();
    }
}

// Vendor, product and version of an SDL joystick GUID in the standard form (16-bit little endian
// bus, name CRC, vendor, zero, product, zero, version), as SDL_GetJoystickGUIDInfo() reads it.
// False for the name-based form, which carries no ids. The GUID is what tells: SDL's vendor and
// product getters return the physical controller's ids for a Steam Virtual Gamepad when Steam
// names it in its virtual gamepad info file, the GUID keeps 28de:11ff.
inline bool joystickGuidUsbIds(const uint8_t guid[16], uint16_t& vendor, uint16_t& product, uint16_t& version)
{
    auto word = [guid](int index) { return (uint16_t)(guid[index * 2] | (guid[index * 2 + 1] << 8)); };
    const uint16_t bus = word(0);
    const bool standardBus = bus < ' ' || bus == 0xFF;   // 0xFF: SDL_HARDWARE_BUS_VIRTUAL
    if (!standardBus || word(3) != 0 || word(5) != 0) {
        vendor = product = version = 0;
        return false;
    }
    vendor = word(2);
    product = word(4);
    version = word(6);
    return true;
}

// Steam Input's virtual gamepad: 28de:11ff, and on macOS a "wired Xbox 360 controller"
// (045e:028e) with version 0, which is how Steam presents it there (SDL's
// SDL_IsJoystickSteamVirtualGamepad() has the same two rules).
inline bool isSteamVirtualGamepad(uint16_t vendor, uint16_t product, uint16_t version, ClientPlatform platform)
{
    if (vendor == VENDOR_VALVE && product == PRODUCT_STEAM_VIRTUAL_GAMEPAD) return true;
    return platform == ClientPlatform::MacOS && vendor == 0x045E && product == 0x028E && version == 0;
}

inline bool isSteamVirtualGamepadGuid(const uint8_t guid[16], ClientPlatform platform)
{
    uint16_t vendor, product, version;
    return joystickGuidUsbIds(guid, vendor, product, version) && isSteamVirtualGamepad(vendor, product, version, platform);
}

// Keeps Steam's virtual gamepads out while the direct driver holds a controller: Steam Input is
// then showing the same physical controller a second time. With no controller held (driver off,
// declined, or nothing connected) the virtual pads are ordinary gamepads; under Steam Input they
// are the only way the controller reaches Moonlight. The owner of the SDL pads (the main thread)
// reports the number of controllers the driver holds and carries out the returned change.
class SteamVirtualGamepadFilter {
public:
    enum Change {
        NoChange,
        HideVirtualPads,      // the first controller is held: drop the virtual pads that are open
        ReadmitVirtualPads,   // the last one is gone and pads were kept out: add them back
    };

    Change setDirectControllers(int count)
    {
        const bool was = m_DirectControllers > 0;
        m_DirectControllers = count > 0 ? count : 0;
        const bool is = m_DirectControllers > 0;
        if (is && !was) return HideVirtualPads;
        if (!is && was && m_KeptOut) {
            m_KeptOut = false;
            return ReadmitVirtualPads;
        }
        return NoChange;
    }

    bool hiding() const { return m_DirectControllers > 0; }

    // True when the SDL pad with this GUID must not be a controller of its own right now. A pad
    // that is kept out is remembered, so the last direct controller leaving brings it back.
    bool shouldHide(const uint8_t guid[16], ClientPlatform platform)
    {
        if (!hiding() || !isSteamVirtualGamepadGuid(guid, platform)) return false;
        m_KeptOut = true;
        return true;
    }

private:
    int m_DirectControllers = 0;
    bool m_KeptOut = false;
};

} // namespace SteamController
