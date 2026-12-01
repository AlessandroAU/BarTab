#pragma once
#include "fleet/protocol.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace usage::fleet {
class Cache;
struct Interface {
    std::string address;
    unsigned index;
    bool ipv6;
    unsigned prefix_length;
};
std::vector<Interface> interfaces(const std::string& host = {});
inline Interface find_interface(const std::string& host) {
    auto matches = interfaces(host);
    if (matches.empty())
        throw std::runtime_error("No local interface for " + host);
    for (const auto& match : matches)
        if (!match.ipv6)
            return match;
    return matches.front();
}
void serve_publishers(Cache& cache, const std::atomic<bool>& stopping,
                      const std::filesystem::path& endpoint = publisher_endpoint(),
                      const std::function<void()>& ready = {});
void advertise(const Interface& iface, const std::string& hostname, std::uint16_t port,
               const std::atomic<bool>& stopping);
} // namespace usage::fleet
