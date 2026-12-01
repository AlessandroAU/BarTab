#include "fleet/server.hpp"
#include <charconv>
#include <csignal>
#include <future>
#include <iostream>
#ifdef _WIN32
#include "windows/platform.hpp"
#endif

namespace {
using namespace usage::fleet;
std::atomic<bool> stopping{};
static_assert(std::atomic<bool>::is_always_lock_free);
void stop(int) {
    stopping.store(true);
}

int run(std::vector<std::string> args) {
    std::string listen;
    bool mdns = true;
    for (std::size_t i = 0; i < args.size(); ++i) {
        auto flag = args[i];
        if (flag.rfind("--", 0) == 0)
            flag.erase(0, 1);
        if (flag == "-listen" && i + 1 < args.size())
            listen = args[++i];
        else if (flag.rfind("-listen=", 0) == 0)
            listen = flag.substr(8);
        else if (flag == "-mdns=false")
            mdns = false;
        else if (flag == "-mdns" || flag == "-mdns=true")
            mdns = true;
        else if (flag == "-help" || flag == "-h") {
            std::cout << "BarTabUsageApi [-listen interface:port] [-mdns=false]\n";
            return 0;
        } else
            throw std::runtime_error("Unknown or incomplete option: " + flag);
    }
    if (listen.empty()) {
        serve_usage_api({}, 8787, mdns, stopping);
        return 0;
    }
    const auto colon = listen.rfind(':');
    if (colon == std::string::npos)
        throw std::runtime_error("Supply -listen interface:port or IP:port");
    auto host = listen.substr(0, colon);
    if (!host.empty() && host.front() == '[' && host.back() == ']')
        host = host.substr(1, host.size() - 2);
    int port{};
    auto last = listen.data() + listen.size();
    auto parsed = std::from_chars(listen.data() + colon + 1, last, port);
    if (parsed.ec != std::errc{} || parsed.ptr != last || port < 0 || port > 65535)
        throw std::runtime_error("Invalid TCP port");
    serve_usage_api(find_interface(host), port, mdns, stopping);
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
        return run(std::move(args));
    } catch (const std::exception& error) {
        std::cerr << "BarTabUsageApi: " << error.what() << '\n';
        return 1;
    }
}
