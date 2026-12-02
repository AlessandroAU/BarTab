#pragma once
#include <string>

namespace usage::host {
// Whether this executable starts when the user logs in. Implemented by
// src/windows/startup.cpp (the Run registry key), src/linux/startup.cpp (an XDG
// autostart entry) and src/macos/startup.cpp (a LaunchAgent).
struct StartupState {
    bool enabled{};
    // Why the state could not be read; the toggle is unavailable while set.
    std::string error;
};
// Which entry to manage. The debug build runs beside an installed copy, so it
// keeps an entry of its own and never replaces or removes the app's.
enum class StartupEntry { App, Debug };
// Enabled only when the entry exists, the desktop has not switched it off,
// and it starts this executable: an entry left by a copy elsewhere reads as
// off, so switching it on points it here.
StartupState startup_state(StartupEntry entry = StartupEntry::App);
// Registers or removes the current executable. Empty on success, otherwise a
// message for the user.
std::string set_startup(bool enabled, StartupEntry entry = StartupEntry::App);
} // namespace usage::host
