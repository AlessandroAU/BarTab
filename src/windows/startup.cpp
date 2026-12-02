#include "host/startup.hpp"
#include "host/platform.hpp"
#include "windows/platform.hpp"
#include <windows.h>
#include <string>
#include <string_view>
#include <vector>

namespace usage::host {
namespace {
constexpr wchar_t key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
// Where Task Manager and Settings > Apps > Startup record that a Run entry is
// switched off, under the same value name, leaving the Run value in place.
constexpr wchar_t approved_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
// The entry the app registered while it was called UsageTracker.
constexpr wchar_t previous_name[] = L"UsageTracker";
const wchar_t* value_name(StartupEntry entry) {
    return entry == StartupEntry::Debug ? L"BarTabDebug" : L"BarTab";
}
std::string describe(LSTATUS status) {
    wchar_t detail[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   static_cast<DWORD>(status), 0, detail, static_cast<DWORD>(std::size(detail)), nullptr);
    return windows::utf8(detail) + "Windows error: " + std::to_string(status);
}
bool missing(LSTATUS status) {
    return status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
}
// A string value of `subkey`, REG_EXPAND_SZ expanded.
LSTATUS read_string(const wchar_t* subkey, const wchar_t* name, std::wstring& value) {
    for (;;) {
        DWORD bytes{};
        auto status = RegGetValueW(HKEY_CURRENT_USER, subkey, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes);
        if (status != ERROR_SUCCESS)
            return status;
        std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 1);
        bytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
        status = RegGetValueW(HKEY_CURRENT_USER, subkey, name, RRF_RT_REG_SZ, nullptr, buffer.data(), &bytes);
        if (status == ERROR_MORE_DATA)
            continue; // Grew between the two reads.
        if (status == ERROR_SUCCESS)
            value.assign(buffer.data());
        return status;
    }
}
LSTATUS write_string(const wchar_t* subkey, const wchar_t* name, const std::wstring& value) {
    HKEY opened{};
    auto status =
        RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &opened, nullptr);
    if (status != ERROR_SUCCESS)
        return status;
    status = RegSetValueExW(opened, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(opened);
    return status;
}
LSTATUS remove_value(const wchar_t* subkey, const wchar_t* name) {
    const auto status = RegDeleteKeyValueW(HKEY_CURRENT_USER, subkey, name);
    return missing(status) ? ERROR_SUCCESS : status;
}
// The executable a Run command starts: the quoted first argument, or the whole
// command when unquoted.
std::wstring command_program(std::wstring command) {
    const auto first = command.find_first_not_of(L" \t");
    if (first == std::wstring::npos)
        return {};
    command.erase(0, first);
    if (command.front() == L'"') {
        const auto close = command.find(L'"', 1);
        return command.substr(1, close == std::wstring::npos ? std::wstring::npos : close - 1);
    }
    const auto last = command.find_last_not_of(L" \t");
    return command.substr(0, last + 1);
}
// Whether Task Manager or Settings switched the entry off. The first byte of
// the 12-byte value is even when enabled (2 or 6) and odd when disabled.
bool switched_off(const wchar_t* name) {
    BYTE flags[64]{};
    DWORD bytes = sizeof(flags);
    return RegGetValueW(HKEY_CURRENT_USER, approved_key, name, RRF_RT_REG_BINARY, nullptr, flags, &bytes) ==
               ERROR_SUCCESS &&
           bytes > 0 && (flags[0] & 1);
}
// An entry left under the old name launches UsageTracker.exe, which the build
// now installs as BarTab.exe beside it: carry it over, renamed, along with
// whether the desktop had switched it off.
void adopt_previous() {
    std::wstring command;
    if (read_string(key, previous_name, command) != ERROR_SUCCESS)
        return;
    constexpr std::wstring_view old_exe = L"UsageTracker.exe", new_exe = L"BarTab.exe";
    if (const auto at = command.rfind(old_exe); at != std::wstring::npos)
        command.replace(at, old_exe.size(), new_exe);
    const auto name = value_name(StartupEntry::App);
    if (write_string(key, name, command) != ERROR_SUCCESS)
        return;
    BYTE flags[64]{};
    DWORD bytes = sizeof(flags);
    if (RegGetValueW(HKEY_CURRENT_USER, approved_key, previous_name, RRF_RT_REG_BINARY, nullptr, flags, &bytes) ==
            ERROR_SUCCESS &&
        RegSetKeyValueW(HKEY_CURRENT_USER, approved_key, name, REG_BINARY, flags, bytes) == ERROR_SUCCESS)
        RegDeleteKeyValueW(HKEY_CURRENT_USER, approved_key, previous_name);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, key, previous_name);
}
} // namespace
StartupState startup_state(StartupEntry entry) {
    if (entry == StartupEntry::App)
        adopt_previous();
    const auto name = value_name(entry);
    std::wstring command;
    const auto status = read_string(key, name, command);
    if (missing(status))
        return {};
    if (status != ERROR_SUCCESS)
        return {false, describe(status)};
    if (switched_off(name))
        return {};
    // Starts this copy, not one moved or unpacked elsewhere. equivalent()
    // also settles case, 8.3 short names and links.
    std::error_code error;
    const auto program = command_program(command);
    return {!program.empty() && std::filesystem::equivalent(program, executable_path(), error), {}};
}
std::string set_startup(bool enabled, StartupEntry entry) {
    const auto name = value_name(entry);
    LSTATUS status = ERROR_SUCCESS;
    if (enabled) {
        const auto executable = executable_path();
        if (executable.empty())
            return "Could not find this program's location.";
        const std::wstring command = L"\"" + executable.wstring() + L"\"";
        // The Run key has a 260-character command limit, including the quotes.
        if (command.size() > 260)
            return describe(ERROR_FILENAME_EXCED_RANGE);
        status = write_string(key, name, command);
    } else
        status = remove_value(key, name);
    // Switching on clears a "disabled" left by Task Manager, which would
    // otherwise keep Windows from running the new entry; switching off leaves
    // nothing behind.
    if (status == ERROR_SUCCESS)
        status = remove_value(approved_key, name);
    // An entry still under the old name would start an old copy as well; the
    // install script relies on this to leave only the copy it installed.
    if (status == ERROR_SUCCESS && entry == StartupEntry::App) {
        status = remove_value(key, previous_name);
        if (status == ERROR_SUCCESS)
            status = remove_value(approved_key, previous_name);
    }
    return status == ERROR_SUCCESS ? std::string{} : describe(status);
}
} // namespace usage::host
