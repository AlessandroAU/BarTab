#include "windows/app.hpp"
#include "host/startup.hpp"
#include "windows/platform.hpp"

namespace usage::windows {
namespace {
// The copy of install.ps1 the install script keeps beside the executable;
// empty for a build or an unzipped copy, which have nothing to uninstall.
std::filesystem::path uninstaller() {
    const auto path = host::executable_directory() / L"install.ps1";
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) ? path : std::filesystem::path{};
}
// Confirms, then hands over to that script, which stops this process and
// removes the install folder. True when it started, and the app should quit.
bool start_uninstall(HWND owner) {
    const auto script = uninstaller();
    if (script.empty())
        return false;
    if (MessageBoxW(owner,
                    L"Remove BarTab from this computer?\n\nYour settings are kept, in case you install it again.",
                    L"Uninstall BarTab", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return false;
    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    const auto powershell = std::filesystem::path(std::wstring(system, length)) /
                            L"WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring command = L"\"" + powershell.wstring() +
                           L"\" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + script.wstring() +
                           L"\" -Uninstall -InstallDir \"" + script.parent_path().wstring() + L"\"";
    // Started from the temporary folder, so it is not inside the folder it deletes.
    wchar_t temporary[MAX_PATH + 1]{};
    GetTempPathW(MAX_PATH + 1, temporary);
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        temporary, &startup, &process)) {
        const auto message = L"Could not start the uninstaller.\n\n" + script.wstring();
        MessageBoxW(owner, message.c_str(), L"BarTab", MB_OK | MB_ICONERROR);
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    log(L"Uninstalling: handed over to " + script.wstring());
    return true;
}
} // namespace

// Opens the native context menu at the pointer, from the widget or the tray icon.
void App::show_menu() {
    using Choice = ui::Frame::MenuChoice;
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    const auto startup = host::startup_state(startup_entry());
    AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(Choice::Settings), L"Settings");
    if (open_mock_panel_)
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(Choice::Debug), L"Mock providers...");
    AppendMenuW(menu,
                MF_STRING | (startup.enabled ? MF_CHECKED : MF_UNCHECKED) |
                    (startup.error.empty() ? 0 : MF_GRAYED),
                static_cast<UINT_PTR>(Choice::Startup), L"Start at boot");
    using update::State;
    if (update_status_.state == State::Available || update_status_.state == State::Ready) {
        const auto label = L"Update to version " + widen(update_status_.latest);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(Choice::Update), label.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    if (!mock_ && !uninstaller().empty())
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(Choice::Uninstall), L"Uninstall BarTab...");
    AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(Choice::Quit), L"Quit");
    // The card, even a pinned settings preview, stays hidden while the menu is open.
    menu_open_ = true;
    hide_hover(true);
    POINT position{};
    GetCursorPos(&position);
    // Foreground first, and a message after, or the menu does not close on an outside click.
    SetForegroundWindow(controller_);
    const auto selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, position.x, position.y, 0,
                                         controller_, nullptr);
    DestroyMenu(menu);
    PostMessageW(controller_, WM_NULL, 0, 0);
    menu_open_ = false;
    if (hover_pinned_)
        show_hover();
    choose_menu(static_cast<Choice>(selected));
}

void App::choose_menu(ui::Frame::MenuChoice choice) {
    using Choice = ui::Frame::MenuChoice;
    switch (choice) {
    case Choice::Settings:
        open_details(true);
        break;
    case Choice::Debug:
        if (open_mock_panel_)
            open_mock_panel_();
        break;
    case Choice::Startup: {
        const auto error = host::set_startup(!host::startup_state(startup_entry()).enabled, startup_entry());
        if (!error.empty()) {
            const auto message = L"Could not change Start at boot.\n\n" + widen(error);
            MessageBoxW(controller_, message.c_str(), L"BarTab", MB_OK | MB_ICONERROR);
        }
        break;
    }
    case Choice::Update:
        install_update();
        break;
    case Choice::Uninstall:
        if (start_uninstall(controller_))
            PostQuitMessage(0);
        break;
    case Choice::ConfirmUninstall: // The menu's own confirmation; Windows asks with a dialog.
        break;
    case Choice::Quit:
        PostQuitMessage(0);
        break;
    case Choice::None:
        break;
    }
}

} // namespace usage::windows
