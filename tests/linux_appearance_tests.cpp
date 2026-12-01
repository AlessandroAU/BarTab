#include "host/platform.hpp"
#include <gio/gio.h>
#include <chrono>
#include <thread>
#include <iostream>
// CTest reports this exit code as skipped (SKIP_RETURN_CODE).
constexpr int skipped = 77;
int main() {
    // Exercise the GSettings fallback in isolation, without reading or changing
    // the user's portal preferences or starting desktop services.
    g_setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/bartab-test-bus", TRUE);
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    g_unsetenv("GTK_THEME");
    // g_settings_new aborts when the schema is not installed.
    GSettingsSchemaSource* source = g_settings_schema_source_get_default();
    GSettingsSchema* schema =
        source ? g_settings_schema_source_lookup(source, "org.gnome.desktop.interface", TRUE) : nullptr;
    if (!schema) {
        std::cout << "SKIP org.gnome.desktop.interface is not installed\n";
        return skipped;
    }
    // GNOME 42 added color-scheme; older schemas carry only the GTK theme name.
    const bool has_scheme = g_settings_schema_has_key(schema, "color-scheme");
    g_settings_schema_unref(schema);
    auto* settings = g_settings_new("org.gnome.desktop.interface");
    auto check = [&](const char* scheme, const char* theme, bool light) {
        if (has_scheme)
            g_settings_set_string(settings, "color-scheme", scheme);
        g_settings_set_string(settings, "gtk-theme", theme);
        std::this_thread::sleep_for(std::chrono::milliseconds(2100));
        if (usage::host::apps_light_theme() != light) {
            std::cerr << "FAIL " << scheme << " / " << theme << '\n';
            return false;
        }
        std::cout << "PASS " << scheme << " / " << theme << '\n';
        return true;
    };
    bool ok = check("default", "Adwaita", true);
    if (has_scheme) {
        ok &= check("prefer-dark", "Adwaita", false);
        ok &= check("prefer-light", "Adwaita-dark", true);
    } else {
        std::cout << "SKIP color-scheme cases: the schema predates GNOME 42\n";
    }
    ok &= check("default", "Adwaita-dark", false);
    ok &= check("default", "Adwaita", true);
    g_object_unref(settings);
    return ok ? 0 : 1;
}
