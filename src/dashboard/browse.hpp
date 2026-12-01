#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace usage::dashboard {
struct Endpoint {
    std::string instance, address;
    std::uint16_t port;
    std::string authority() const {
        const auto host = address.find(':') == std::string::npos ? address : "[" + address + "]";
        return host + ":" + std::to_string(port);
    }
};
// Query the BarTab service on every selected local address; report replies as they arrive.
std::size_t browse(const std::string& interface, const std::atomic<bool>& stopping,
                   const std::function<void(Endpoint)>& found);
} // namespace usage::dashboard
