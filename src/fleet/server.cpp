#include "fleet/server.hpp"
#include "fleet/http.hpp"
#include <future>
#include <iostream>
#include <map>

namespace usage::fleet {
namespace {
using namespace std::chrono_literals;
struct Advertisement {
    std::atomic<bool> stop{};
    std::future<void> worker;
    ~Advertisement() {
        stop = true;
    } // The future joins before the flag is destroyed.
};

void announce(const std::optional<Interface>& selected, bool ipv4_only, const std::string& device, int port,
              const std::atomic<bool>& stopping) {
    using Key = std::pair<unsigned, std::string>;
    std::map<Key, Advertisement> active;
    while (!stopping) {
        std::map<Key, Interface> wanted;
        std::vector<Interface> addresses;
        try {
            addresses = selected ? std::vector<Interface>{*selected} : interfaces();
        } catch (const std::system_error&) {
            // Adapter enumeration can fail transiently as the machine resumes or changes networks.
        }
        for (const auto& iface : addresses) {
            if (ipv4_only && iface.ipv6)
                continue;
            if (!selected && (iface.address.rfind("127.", 0) == 0 || iface.address == "::1"))
                continue;
            wanted.emplace(Key{iface.index, iface.address}, iface);
        }
        for (auto it = active.begin(); it != active.end();) {
            if (!wanted.count(it->first) || it->second.worker.wait_for(0s) == std::future_status::ready)
                it = active.erase(it);
            else
                ++it;
        }
        for (const auto& [key, iface] : wanted) {
            auto [it, added] = active.try_emplace(key);
            if (added) {
                auto& stop = it->second.stop;
                it->second.worker = std::async(std::launch::async, [&, iface, port] {
                    advertise(iface, device, static_cast<std::uint16_t>(port), stop);
                });
            }
        }
        for (int tick = 0; tick < 50 && !stopping; ++tick)
            std::this_thread::sleep_for(100ms);
    }
    for (auto& entry : active)
        entry.second.stop = true;
}
} // namespace

void serve_usage_api(const std::optional<Interface>& iface, int port, bool mdns, std::atomic<bool>& stopping,
                     const std::filesystem::path& endpoint) {
    char device[256]{};
    if (gethostname(device, sizeof(device) - 1) != 0)
        throw std::runtime_error("Cannot read hostname");
    Cache cache(device);
    httplib::Server http;
    configure_http(http, cache);
    http.set_socket_options([](socket_t fd) {
#ifdef _WIN32
        httplib::set_socket_opt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        httplib::set_socket_opt(fd, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    });
    std::future<void> server, discovery;
    auto start = [&] {
        cache.open_history(history_path(false));
        std::string address = iface ? iface->address : "::";
        auto bind = [&] {
            http.set_address_family(address.find(':') == address.npos ? AF_INET : AF_INET6);
            return port ? (http.bind_to_port(address, port) ? port : -1) : http.bind_to_any_port(address);
        };
        int bound = bind();
        if (bound <= 0 && !iface) {
            http.stop(); // Clear cpp-httplib's failed-bind state before the IPv4-only retry.
            address = "0.0.0.0";
            bound = bind();
        }
        if (bound <= 0)
            throw std::runtime_error("Cannot bind Usage API on TCP port " + std::to_string(port));
        server = std::async(std::launch::async, [&] {
            if (!http.listen_after_bind() && !stopping)
                stopping = true;
        });
        http.wait_until_ready();
        if (mdns)
            discovery =
                std::async(std::launch::async, [&, bound, ipv4_only = address.find(':') == address.npos] {
                    announce(iface, ipv4_only, device, bound, stopping);
                });
        std::cerr << "Serving http://" << (address.find(':') == address.npos ? address : "[" + address + "]")
                  << ':' << bound << "/v1/usage\n";
    };
    std::exception_ptr error;
    try {
        // Acquire the machine's local publisher socket before exposing any network listener.
        serve_publishers(cache, stopping, endpoint, start);
    } catch (...) {
        error = std::current_exception();
    }
    stopping = true;
    http.stop();
    if (server.valid())
        server.get();
    if (discovery.valid())
        discovery.get();
    if (error)
        std::rethrow_exception(error);
}
} // namespace usage::fleet
