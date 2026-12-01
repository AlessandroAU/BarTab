#pragma once
#include "fleet/platform.hpp"
#include <optional>

namespace usage::fleet {
// An empty interface serves all local addresses and tracks LAN interfaces for discovery.
void serve_usage_api(const std::optional<Interface>& iface, int port, bool mdns, std::atomic<bool>& stopping,
                     const std::filesystem::path& endpoint = publisher_endpoint());
} // namespace usage::fleet
