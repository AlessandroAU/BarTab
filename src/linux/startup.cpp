#include "host/startup.hpp"
#include "host/platform.hpp"
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string_view>

namespace usage::host {
namespace {
std::string file_name(StartupEntry entry) {
    return entry == StartupEntry::Debug ? "BarTabDebug" : "BarTab";
}
// An XDG autostart entry, which GNOME, KDE, XFCE and most other desktops run at
// login: $XDG_CONFIG_HOME/autostart/BarTab.desktop.
std::filesystem::path entry_path(StartupEntry entry) {
    std::filesystem::path base;
    if (const char* config = std::getenv("XDG_CONFIG_HOME");
        config && std::filesystem::path(config).is_absolute())
        base = config;
    else if (const char* home = std::getenv("HOME"); home && *home)
        base = std::filesystem::path(home) / ".config";
    return base.empty() ? base : base / "autostart" / (file_name(entry) + ".desktop");
}
// The desktop-entry file format's string escaping.
std::string escaped(const std::string& value) {
    std::string result;
    for (const char c : value) {
        if (c == '\\')
            result += "\\\\";
        else if (c == '\n')
            result += "\\n";
        else if (c == '\t')
            result += "\\t";
        else if (c == '\r')
            result += "\\r";
        else
            result += c;
    }
    return result;
}
std::string unescaped(const std::string& value) {
    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 == value.size()) {
            result += value[i];
            continue;
        }
        switch (value[++i]) {
        case 's': result += ' '; break;
        case 'n': result += '\n'; break;
        case 't': result += '\t'; break;
        case 'r': result += '\r'; break;
        case '\\': result += '\\'; break;
        default: result += '\\'; result += value[i];
        }
    }
    return result;
}
// Exec quoting: the path in double quotes with ", `, $ and \ escaped, and %,
// the field-code marker, doubled; then the file format's escaping on top,
// which doubles every backslash again.
std::string exec_argument(const std::string& value) {
    std::string argument = "\"";
    for (const char c : value) {
        if (c == '"' || c == '`' || c == '$' || c == '\\')
            argument += '\\';
        if (c == '%')
            argument += '%';
        argument += c;
    }
    return escaped(argument + '"');
}
// The program an Exec value starts, undoing exec_argument() or reading an
// unquoted first argument.
std::string exec_program(const std::string& value) {
    std::string text;
    const auto plain = unescaped(value);
    for (std::size_t i = 0; i < plain.size(); ++i) {
        text += plain[i];
        if (plain[i] == '%' && i + 1 < plain.size() && plain[i + 1] == '%')
            ++i;
    }
    std::string program;
    if (text.empty() || text.front() != '"')
        return text.substr(0, text.find_first_of(" \t"));
    for (std::size_t i = 1; i < text.size() && text[i] != '"'; ++i) {
        if (text[i] == '\\' && i + 1 < text.size())
            ++i;
        program += text[i];
    }
    return program;
}
std::string trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos)
        return {};
    return std::string(text.substr(first, text.find_last_not_of(" \t\r") - first + 1));
}
struct Entry {
    // Desktops switch an entry off in place rather than deleting it.
    bool disabled{};
    std::string program;
};
Entry parse(const std::string& text) {
    Entry entry;
    std::istringstream lines(text);
    std::string line;
    bool main_group = false;
    while (std::getline(lines, line)) {
        line = trimmed(line);
        if (line.empty() || line.front() == '#')
            continue;
        if (line.front() == '[') {
            main_group = line == "[Desktop Entry]";
            continue;
        }
        const auto equals = line.find('=');
        if (!main_group || equals == std::string::npos)
            continue;
        const auto key = trimmed(std::string_view(line).substr(0, equals));
        const auto value = trimmed(std::string_view(line).substr(equals + 1));
        if (key == "Hidden")
            entry.disabled = entry.disabled || value == "true";
        else if (key == "X-GNOME-Autostart-enabled")
            entry.disabled = entry.disabled || value == "false";
        else if (key == "Exec")
            entry.program = exec_program(value);
    }
    return entry;
}
// The app was called UsageTracker, and so was its entry and executable; the
// build now installs BarTab beside where UsageTracker was. The entry moves over,
// renamed, keeping whether it was switched on.
void adopt_previous(const std::filesystem::path& path) {
    std::error_code error;
    const auto previous = path.parent_path() / "UsageTracker.desktop";
    if (std::filesystem::exists(path, error) || !std::filesystem::exists(previous, error))
        return;
    std::ifstream in(previous);
    std::stringstream contents;
    contents << in.rdbuf();
    auto text = contents.str();
    const auto replace = [&text](std::string_view from, std::string_view to, bool last) {
        const auto at = last ? text.rfind(from) : text.find(from);
        if (at != std::string::npos)
            text.replace(at, from.size(), to);
    };
    replace("Name=UsageTracker", "Name=BarTab", false);
    replace("/UsageTracker\"", "/BarTab\"", true);
    {
        std::ofstream out(path, std::ios::trunc);
        out << text;
        if (!out.good())
            return;
    }
    std::filesystem::remove(previous, error);
}
} // namespace
StartupState startup_state(StartupEntry kind) {
    const auto path = entry_path(kind);
    if (path.empty())
        return {false, "No home folder to keep an autostart entry in."};
    if (kind == StartupEntry::App)
        adopt_previous(path);
    std::ifstream file(path);
    if (!file)
        return {};
    std::stringstream contents;
    contents << file.rdbuf();
    const auto entry = parse(contents.str());
    // Starts this copy, not one moved or unpacked elsewhere; equivalent()
    // also sees through symbolic links.
    std::error_code error;
    return {!entry.disabled && !entry.program.empty() &&
                std::filesystem::equivalent(entry.program, executable_path(), error),
            {}};
}
std::string set_startup(bool enabled, StartupEntry kind) {
    const auto path = entry_path(kind);
    if (path.empty())
        return "No home folder to keep an autostart entry in.";
    std::error_code error;
    // An entry still under the old name would start an old copy as well; the
    // install script relies on this to leave only the copy it installed.
    if (kind == StartupEntry::App)
        std::filesystem::remove(path.parent_path() / "UsageTracker.desktop", error);
    if (!enabled) {
        std::filesystem::remove(path, error);
        return error ? "Could not remove " + path.string() + ": " + error.message() : std::string{};
    }
    // An executable replaced by an update while running reads as
    // "BarTab (deleted)": nothing to register until it is started again.
    const auto executable = executable_path();
    if (executable.empty() || !std::filesystem::exists(executable, error))
        return "Could not find this program's location.";
    std::filesystem::create_directories(path.parent_path(), error);
    auto temporary = path;
    temporary += ".tmp";
    {
        std::ofstream file(temporary, std::ios::trunc);
        // TryExec lets desktops skip the entry once the executable is gone.
        file << "[Desktop Entry]\nType=Application\nName="
             << (kind == StartupEntry::Debug ? "BarTab (debug)" : "BarTab")
             << "\nComment=Codex and Claude usage widget\nTryExec=" << escaped(executable.string())
             << "\nExec=" << exec_argument(executable.string())
             << "\nTerminal=false\nX-GNOME-Autostart-enabled=true\n";
        if (!file.good())
            return "Could not write " + temporary.string() + ".";
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return "Could not write " + path.string() + ".";
    }
    return {};
}
} // namespace usage::host
