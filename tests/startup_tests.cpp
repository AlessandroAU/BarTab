#include "host/platform.hpp"
#include "host/startup.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace usage::host;
namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::cout << "FAILED: " << what << '\n';
        ++failures;
    }
}
// Toggles startup on, checks what was registered, and off again (twice, since
// turning off an absent entry must also succeed). `registered` checks that the
// platform stored this executable, quoted.
template <typename Registered> bool round_trip(Registered registered, StartupEntry entry = StartupEntry::App) {
    bool ok = !startup_state(entry).enabled && startup_state(entry).error.empty();
    ok = ok && set_startup(true, entry).empty() && startup_state(entry).enabled;
    ok = ok && registered();
    ok = ok && set_startup(false, entry).empty() && !startup_state(entry).enabled;
    return ok && set_startup(false, entry).empty();
}
// The debug build's entry is separate: switching it on leaves the app's off,
// and switching the app's off leaves the debug one on.
void check_debug_entry() {
    check(set_startup(true, StartupEntry::Debug).empty(), "debug entry switches on");
    check(startup_state(StartupEntry::Debug).enabled, "debug entry reads as on");
    check(!startup_state(StartupEntry::App).enabled, "debug entry leaves the app's entry off");
    check(set_startup(false, StartupEntry::App).empty() && startup_state(StartupEntry::Debug).enabled,
          "removing the app's entry keeps the debug one");
    check(set_startup(false, StartupEntry::Debug).empty() && !startup_state(StartupEntry::Debug).enabled,
          "debug entry switches off");
}
} // namespace
int main() {
#ifdef _WIN32
    // Sandbox HKCU so the test never touches the real Run key.
    const auto sandbox = L"Software\\BarTabStartupTest-" + std::to_wstring(GetCurrentProcessId());
    HKEY key{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, sandbox.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key,
                        nullptr) != ERROR_SUCCESS)
        return 1;
    if (RegOverridePredefKey(HKEY_CURRENT_USER, key) != ERROR_SUCCESS) {
        RegCloseKey(key);
        RegDeleteTreeW(HKEY_CURRENT_USER, sandbox.c_str());
        return 1;
    }
    const auto run = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    const auto approved = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
    const auto command = [&](const wchar_t* name) {
        wchar_t value[32768]{};
        DWORD bytes = sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER, run, name, RRF_RT_REG_SZ, nullptr, value, &bytes) == ERROR_SUCCESS
                   ? std::wstring(value)
                   : std::wstring{};
    };
    const auto set_command = [&](const wchar_t* name, const std::wstring& value) {
        return RegSetKeyValueW(HKEY_CURRENT_USER, run, name, REG_SZ, value.c_str(),
                               static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    };
    // What Task Manager writes: a 12-byte value whose first byte is 3 when off.
    const auto set_approved = [&](const wchar_t* name, BYTE state) {
        BYTE flags[12]{state};
        return RegSetKeyValueW(HKEY_CURRENT_USER, approved, name, REG_BINARY, flags, sizeof(flags)) ==
               ERROR_SUCCESS;
    };
    const auto has_approved = [&](const wchar_t* name) {
        BYTE flags[64]{};
        DWORD bytes = sizeof(flags);
        return RegGetValueW(HKEY_CURRENT_USER, approved, name, RRF_RT_REG_BINARY, nullptr, flags, &bytes) ==
               ERROR_SUCCESS;
    };
    const std::wstring here = L"\"" + executable_path().wstring() + L"\"";
    check(round_trip([&] { return command(L"BarTab") == here; }), "round trip");
    check(round_trip([&] { return command(L"BarTabDebug") == here; }, StartupEntry::Debug), "debug round trip");
    check_debug_entry();

    // Switched off in Task Manager: the Run value stays but reads as off, and
    // switching it on again clears the flag so Windows runs it.
    check(set_startup(true).empty() && set_approved(L"BarTab", 3), "Task Manager disables the entry");
    check(!startup_state().enabled && command(L"BarTab") == here, "a disabled entry reads as off");
    check(set_approved(L"BarTab", 2) && startup_state().enabled, "a re-enabled entry reads as on");
    check(set_approved(L"BarTab", 3) && set_startup(true).empty() && !has_approved(L"BarTab") &&
              startup_state().enabled,
          "switching on clears the disabled flag");
    check(set_approved(L"BarTab", 3) && set_startup(false).empty() && !has_approved(L"BarTab"),
          "switching off removes the flag too");

    // An entry for a copy elsewhere reads as off, and switching on points it here.
    check(set_command(L"BarTab", L"\"C:\\Elsewhere\\BarTab.exe\"") && !startup_state().enabled,
          "another copy's entry reads as off");
    check(set_startup(true).empty() && command(L"BarTab") == here && startup_state().enabled,
          "switching on takes the entry over");
    // Unquoted and differently cased, it is still this executable.
    std::wstring upper = executable_path().wstring();
    for (auto& c : upper)
        c = static_cast<wchar_t>(towupper(c));
    check(set_command(L"BarTab", upper) && startup_state().enabled, "an unquoted, upper-case path matches");
    check(set_startup(false).empty(), "cleanup");

    // An entry from when the app was called UsageTracker moves to the new name
    // and executable, keeping Task Manager's flag. That executable is not this
    // one, so it reads as off here.
    check(set_command(L"UsageTracker", L"\"C:\\Tools\\UsageTracker\\UsageTracker.exe\"") &&
              set_approved(L"UsageTracker", 3),
          "old entry written");
    check(!startup_state().enabled && command(L"UsageTracker").empty() && !has_approved(L"UsageTracker") &&
              has_approved(L"BarTab") && command(L"BarTab") == L"\"C:\\Tools\\UsageTracker\\BarTab.exe\"",
          "old entry migrates");
    check(set_startup(false).empty() && !has_approved(L"BarTab"), "cleanup after migration");
    // Switching on or off removes an entry left under the old name, so it
    // cannot start an old copy too; the debug entry leaves it alone.
    const std::wstring old_copy = L"\"C:\\Old\\UsageTracker.exe\"";
    check(set_command(L"UsageTracker", old_copy) && set_startup(true, StartupEntry::Debug).empty() &&
              command(L"UsageTracker") == old_copy && set_startup(false, StartupEntry::Debug).empty(),
          "the debug entry leaves the old entry alone");
    check(set_startup(true).empty() && command(L"UsageTracker").empty() && command(L"BarTab") == here,
          "switching on removes the old entry");
    check(set_command(L"UsageTracker", old_copy) && set_approved(L"UsageTracker", 3) && set_startup(false).empty() &&
              command(L"UsageTracker").empty() && !has_approved(L"UsageTracker") && command(L"BarTab").empty(),
          "switching off removes the old entry too");
    // The debug build never adopts the old entry.
    check(set_command(L"UsageTracker", here) && !startup_state(StartupEntry::Debug).enabled &&
              !command(L"UsageTracker").empty(),
          "debug build leaves the old entry alone");
    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    RegCloseKey(key);
    RegDeleteTreeW(HKEY_CURRENT_USER, sandbox.c_str());
#else
    // Point the per-user folders at a scratch directory.
    const auto sandbox =
        std::filesystem::temp_directory_path() /
        ("usage-startup-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(sandbox);
    setenv("HOME", sandbox.c_str(), 1);
    setenv("XDG_CONFIG_HOME", (sandbox / "config").c_str(), 1);
#ifdef __APPLE__
    const auto entry = sandbox / "Library/LaunchAgents/com.bartab.app.plist";
#else
    const auto entry = sandbox / "config/autostart/BarTab.desktop";
#endif
    const auto read = [&] {
        std::ifstream file(entry);
        std::stringstream contents;
        contents << file.rdbuf();
        return contents.str();
    };
    const auto write = [&](const std::filesystem::path& path, const std::string& text) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::trunc);
        file << text;
    };
    check(round_trip([&] { return read().find(executable_path().string()) != std::string::npos; }), "round trip");
    check_debug_entry();
#ifndef __APPLE__
    const auto exe = executable_path().string();
    check(set_startup(true).empty() && read().find("\nTryExec=" + exe + "\n") != std::string::npos,
          "the entry names the executable for TryExec");
    // A desktop that switched the entry off in place leaves it disabled,
    // however it spaces the key.
    for (const char* off : {"Hidden=true\n", "Hidden = true\n", "X-GNOME-Autostart-enabled=false\n"}) {
        check(set_startup(true).empty(), "switch on");
        {
            std::ofstream file(entry, std::ios::app);
            file << off;
        }
        check(!startup_state().enabled, off);
    }
    // Only the [Desktop Entry] group counts.
    check(set_startup(true).empty(), "switch on");
    {
        std::ofstream file(entry, std::ios::app);
        file << "[Desktop Action other]\nHidden=true\n";
    }
    check(startup_state().enabled, "keys in other groups are ignored");
    // An entry for a copy elsewhere reads as off, and switching on points it here.
    write(entry, "[Desktop Entry]\nType=Application\nExec=\"/opt/elsewhere/BarTab\"\n");
    check(!startup_state().enabled, "another copy's entry reads as off");
    check(set_startup(true).empty() && startup_state().enabled, "switching on takes the entry over");
    // A path that needs every kind of escaping reads back as itself, through a
    // symbolic link to this executable. Written by hand: each quoting escape
    // and each literal backslash doubles again in the file.
    const auto odd = sandbox / "odd dir \"$`\\%x" / "BarTab";
    std::filesystem::create_directories(odd.parent_path());
    std::filesystem::create_symlink(exe, odd);
    std::string argument = "\"";
    for (const char c : odd.string()) {
        if (c == '"' || c == '`' || c == '$' || c == '\\')
            argument += "\\\\";
        if (c == '%')
            argument += '%';
        if (c == '\\')
            argument += "\\\\";
        else
            argument += c;
    }
    write(entry, "[Desktop Entry]\nExec=" + argument + "\" --flag\n");
    check(startup_state().enabled, "an escaped Exec path through a link matches");
    write(entry, "[Desktop Entry]\nExec=" + exe + " --flag\n");
    check(startup_state().enabled, "an unquoted Exec path matches");
    check(set_startup(false).empty(), "cleanup");
    // An entry from when the app was called UsageTracker moves to the new name
    // and executable. That executable is not this one, so it reads as off here.
    const auto previous = entry.parent_path() / "UsageTracker.desktop";
    write(previous, "[Desktop Entry]\nType=Application\nName=UsageTracker\n"
                    "Exec=\"/opt/UsageTracker/UsageTracker\"\nX-GNOME-Autostart-enabled=true\n");
    check(!startup_state().enabled && !std::filesystem::exists(previous) &&
              read().find("Name=BarTab\n") != std::string::npos &&
              read().find("Exec=\"/opt/UsageTracker/BarTab\"") != std::string::npos,
          "old entry migrates");
    check(set_startup(false).empty(), "cleanup after migration");
    // Switching on or off removes an entry left under the old name, so it
    // cannot start an old copy too; the debug entry leaves it alone.
    const std::string old_entry = "[Desktop Entry]\nExec=\"/opt/UsageTracker/UsageTracker\"\n";
    write(previous, old_entry);
    check(set_startup(true, StartupEntry::Debug).empty() && std::filesystem::exists(previous) &&
              set_startup(false, StartupEntry::Debug).empty(),
          "the debug entry leaves the old entry alone");
    // Written after the app's entry exists, so reading the state does not adopt it.
    check(set_startup(true).empty(), "switch on");
    write(previous, old_entry);
    check(set_startup(true).empty() && !std::filesystem::exists(previous) && startup_state().enabled,
          "switching on removes the old entry");
    write(previous, old_entry);
    check(set_startup(false).empty() && !std::filesystem::exists(previous) && !std::filesystem::exists(entry),
          "switching off removes the old entry too");
#endif
    std::error_code ignored;
    std::filesystem::remove_all(sandbox, ignored);
#endif
    const bool ok = failures == 0;
    std::cout << (ok ? "Startup toggle registers this executable in an isolated location\n"
                     : "Startup test failed\n");
    return ok ? 0 : 1;
}
