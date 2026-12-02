#include "host/startup.hpp"
#include "windows/app.hpp"
#include "windows/platform.hpp"
#include <exception>
#ifdef BARTAB_MOCK
#include "windows/mock_panel.hpp"
// The debug build runs beside an installed copy, so it takes its own mutex.
constexpr wchar_t instance_mutex[] = L"Local\\BarTab.Debug";
constexpr auto startup_entry = usage::host::StartupEntry::Debug;
#else
constexpr wchar_t instance_mutex[] = L"Local\\BarTab.Prototype";
constexpr auto startup_entry = usage::host::StartupEntry::App;
#endif

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argument_count{};
    auto arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    // From the install scripts: register or remove this executable's login
    // entry and exit, leaving any running copy alone. 0 on success.
    for (int i = 1; i < argument_count; ++i) {
        const std::wstring argument = arguments[i];
        if (argument != L"--start-at-login" && argument != L"--no-start-at-login")
            continue;
        LocalFree(arguments);
        const auto error = usage::host::set_startup(argument == L"--start-at-login", startup_entry);
        if (!error.empty())
            usage::host::log("Could not change Start at login from the command line: " + error);
        return error.empty() ? 0 : 1;
    }
    bool updated = false;
    for (int i = 1; i < argument_count; ++i)
        if (std::wstring(arguments[i]) == L"--updated")
            updated = true;
    // Started by an update: the previous version is still quitting, so wait
    // for it to let go of the instance rather than giving up at once.
    HANDLE mutex{};
    for (int attempt = 0;; ++attempt) {
        mutex = CreateMutexW(nullptr, FALSE, instance_mutex);
        if (mutex && GetLastError() != ERROR_ALREADY_EXISTS)
            break;
        if (mutex)
            CloseHandle(mutex);
        if (!mutex || !updated || attempt >= 100) {
            LocalFree(arguments);
            return mutex ? 2 : 1;
        }
        Sleep(100);
    }
    bool smoke = false;
    bool live_test = false;
    bool reset = false;
    for (int i = 1; i < argument_count; ++i)
        if (std::wstring(arguments[i]) == L"--smoke-test")
            smoke = true;
    for (int i = 1; i < argument_count; ++i)
        if (std::wstring(arguments[i]) == L"--live-smoke-test")
            live_test = true;
    for (int i = 1; i < argument_count; ++i)
        if (std::wstring(arguments[i]) == L"--reset")
            reset = true;
    LocalFree(arguments);
    int result = 1;
    try {
#ifdef BARTAB_MOCK
        constexpr bool mock_build = true;
#else
        constexpr bool mock_build = false;
#endif
        // Start over from the default settings.
        if (reset && !smoke) {
            std::error_code error;
            std::filesystem::remove(usage::windows::App::settings_file(mock_build), error);
            usage::windows::log(error ? L"Could not remove the settings file."
                                      : L"Settings reset from the command line.");
        }
#ifdef BARTAB_MOCK
        using namespace usage::windows;
        // Smoke tests keep their fixed demo data; the panel drives everything else.
        auto mock =
            smoke ? nullptr
                  : std::make_shared<usage::host::MockProviders>(usage::mock_presets().front().scenario);
        App app(smoke, live_test, mock);
        std::unique_ptr<MockPanel> panel;
        if (mock) {
            panel = std::make_unique<MockPanel>(
                mock, [&app] { app.mock_changed(); }, [&app] { app.celebrate(); },
                [&app](usage::host::SimulatedRelease release) { app.simulate_update(release); });
            app.set_mock_panel([&panel] { panel->show(); });
            panel->show();
        }
        result = app.run();
#else
        usage::windows::App app(smoke, live_test);
        result = app.run();
#endif
    } catch (const std::exception& error) {
        const std::string text = error.what();
        usage::windows::log(L"Fatal error: " + std::wstring(text.begin(), text.end()));
    }
    CloseHandle(mutex);
    return result;
}
