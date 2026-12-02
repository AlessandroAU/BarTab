#include "dashboard/fleet.hpp"
#include "dashboard_assets.hpp"
#include <httplib.h>
#include "fleet/peer.hpp"
#include <charconv>
#include <csignal>
#include <future>
#include <iostream>
#include <thread>
#ifdef _WIN32
#include "windows/platform.hpp"
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace {
using namespace usage::dashboard;
using namespace std::chrono_literals;
std::atomic<bool> stopping{};
static_assert(std::atomic<bool>::is_always_lock_free);
void stop(int) {
    stopping = true;
}
void open_browser(const std::string& url) {
#ifdef _WIN32
    const auto wide = usage::windows::widen(url);
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr,
                                               SW_SHOWNORMAL)) <= 32)
        std::cerr << "Could not open the browser. Open " << url << " manually.\n";
#else
    // Pass the URL as one argument, never through a shell.
    char* args[] = {const_cast<char*>("xdg-open"), const_cast<char*>(url.c_str()), nullptr};
    pid_t child{};
    if (posix_spawnp(&child, args[0], nullptr, nullptr, args, environ) != 0) {
        std::cerr << "Could not open the browser. Open " << url << " manually.\n";
        return;
    }
    std::thread([child] {
        int status{};
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    }).detach();
#endif
}

int run(const std::vector<std::string>& args) {
    std::string interface, listen = "0.0.0.0:8788";
    bool browser = true;
    for (size_t i = 0; i < args.size(); ++i) {
        auto arg = args[i];
        if (arg.rfind("--", 0) == 0)
            arg.erase(0, 1);
        if (arg == "-h" || arg == "-help") {
            std::cout << "BarTabDashboard [-listen IP:port] [-interface name-or-IP] [-no-browser]\n"
                         "Defaults: serve on 0.0.0.0:8788, discover on all active interfaces, and open the browser.\n";
            return 0;
        }
        if (arg == "-no-browser") {
            browser = false;
            continue;
        }
        auto split = arg.find('=');
        auto key = arg.substr(0, split);
        if (key != "-listen" && key != "-interface")
            throw std::runtime_error("Unknown option: " + arg);
        if (split == arg.npos && i + 1 == args.size())
            throw std::runtime_error("Missing value for " + key);
        (key == "-listen" ? listen : interface) = split == arg.npos ? args[++i] : arg.substr(split + 1);
    }
    auto colon = listen.rfind(':');
    if (colon == listen.npos)
        throw std::runtime_error("Use -listen IP:port");
    auto host = listen.substr(0, colon);
    if (host.size() > 2 && host.front() == '[' && host.back() == ']')
        host = host.substr(1, host.size() - 2);
    int port{};
    const auto end = listen.data() + listen.size();
    const auto parsed = std::from_chars(listen.data() + colon + 1, end, port);
    if (parsed.ec != std::errc{} || parsed.ptr != end || port < 0 || port > 65535 || host.empty())
        throw std::runtime_error("Invalid dashboard listen address: " + listen);

    usage::fleet::History history(usage::fleet::history_path(true));
    Fleet fleet(history);
    httplib::Server http;
    http.set_accept_handler([](socket_t socket) { return usage::fleet::local_connection(socket); });
    http.new_task_queue = [] { return new httplib::ThreadPool(2, 8, 64); };
    http.set_read_timeout(5s);
    http.set_write_timeout(10s);
    http.set_payload_max_length(1024);
    http.set_default_headers(
        {{"Cache-Control", "no-cache"},
         {"X-Content-Type-Options", "nosniff"},
         {"Content-Security-Policy",
          "default-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'"}});
    http.Get("/", [](const auto&, auto& r) { r.set_content(assets::html, "text/html; charset=utf-8"); });
    http.Get("/dashboard.css", [](const auto&, auto& r) { r.set_content(assets::css, "text/css"); });
    http.Get("/dashboard.js", [](const auto&, auto& r) { r.set_content(assets::js, "text/javascript"); });
    http.Get("/api/history/series",
             [&](const auto&, auto& r) { r.set_content(history.series().dump(), "application/json"); });
    http.Get("/api/history/calendar", [&](const httplib::Request& req, httplib::Response& r) {
        const auto id = req.get_param_value("series");
        std::int64_t series{};
        const auto parsed = std::from_chars(id.data(), id.data() + id.size(), series);
        const auto now = std::time(nullptr);
        const int current = usage::local_month(now);
        int month = current;
        if (req.has_param("month")) {
            const auto value = req.get_param_value("month");
            if (value.size() != 7 || value[4] != '-' ||
                value.find_first_not_of("0123456789") != 4 ||
                value.find_first_not_of("0123456789", 5) != std::string::npos) {
                r.status = 400;
                return;
            }
            const int m = std::stoi(value.substr(5));
            month = std::stoi(value.substr(0, 4)) * 12 + m - 1;
            if (m < 1 || m > 12 || month < 1971 * 12 || month > current) {
                r.status = 400;
                return;
            }
        }
        if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size() || series <= 0) {
            r.status = 400;
            return;
        }
        r.set_content(history.calendar(series, month, now).dump(), "application/json");
    });
    http.Get("/api/history/trend", [&](const httplib::Request& req, httplib::Response& r) {
        const auto id = req.get_param_value("series");
        const auto range = req.get_param_value("days");
        const auto end = id.data() + id.size();
        std::int64_t series{};
        const auto parsed = std::from_chars(id.data(), end, series);
        if (parsed.ec != std::errc{} || parsed.ptr != end || series <= 0 ||
            (range != "1" && range != "7" && range != "30")) {
            r.status = 400;
            return;
        }
        r.set_content(history.trend(series, std::stoi(range), std::time(nullptr)).dump(), "application/json");
    });
    http.Get("/api/fleet", [&](const auto&, auto& r) {
        r.set_content(fleet.snapshot().dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                      "application/json");
    });
    http.set_address_family(host.find(':') == host.npos ? AF_INET : AF_INET6);
    if (!port)
        port = http.bind_to_any_port(host);
    else if (!http.bind_to_port(host, port))
        port = -1;
    if (port <= 0)
        throw std::runtime_error("Cannot bind dashboard to " + listen);
    auto display = host == "0.0.0.0"             ? "localhost"
                   : host == "::"                ? "[::1]"
                   : host.find(':') != host.npos ? "[" + host + "]"
                                                 : host;
    const auto url = "http://" + std::string(display) + ':' + std::to_string(port) + '/';
    std::cerr << "BarTab dashboard: " << url << " (listening on " << host << ")\n";
    auto server = std::async(std::launch::async, [&] {
        auto ok = http.listen_after_bind();
        stopping = true;
        return ok;
    });
    std::vector<std::future<void>> workers;
    std::exception_ptr failure;
    try {
        http.wait_until_ready();
        if (browser && http.is_running())
            open_browser(url);
        for (unsigned i = 0; i < 4; ++i)
            workers.push_back(std::async(std::launch::async, [&] { fleet.poll_agents(stopping); }));
        while (!stopping) {
            auto next = std::chrono::steady_clock::now() + 5s;
            try {
                auto count = browse(interface, stopping, [&](Endpoint ep) { fleet.observe(std::move(ep)); });
                fleet.discovery_status(
                    count
                        ? ""
                        : "No usable multicast interface. Check the LAN connection and interface selection.");
            } catch (const std::exception& error) {
                fleet.discovery_status(error.what());
            }
            while (!stopping && std::chrono::steady_clock::now() < next)
                std::this_thread::sleep_for(100ms);
        }
    } catch (...) {
        failure = std::current_exception();
    }
    stopping = true;
    http.stop();
    for (auto& w : workers)
        w.get();
    if (failure)
        std::rethrow_exception(failure);
    if (!server.get())
        throw std::runtime_error("Dashboard HTTP listener failed");
    return 0;
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    try {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i) {
#ifdef _WIN32
            args.push_back(usage::windows::utf8(argv[i]));
#else
            args.emplace_back(argv[i]);
#endif
        }
        return run(args);
    } catch (const std::exception& e) {
        std::cerr << "BarTabDashboard: " << e.what() << '\n';
        return 1;
    }
}
