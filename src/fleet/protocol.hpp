#pragma once
#include <cstdlib>
#include <filesystem>
#include <string_view>

namespace usage::fleet {
constexpr std::size_t max_snapshot = 16384;
inline constexpr std::string_view withdraw_message = R"({"withdraw":true})";
inline std::filesystem::path publisher_endpoint() {
#ifdef _WIN32
    return LR"(\\.\pipe\BarTab.Fleet.v1)";
#else
    const char* path = std::getenv("BARTAB_USAGE_API_SOCKET");
    if (!path || !*path)
        path = std::getenv("BARTAB_FLEET_SOCKET"); // Existing managed installations.
    return path && *path ? path : "@BarTab.UsageApi.v1";
#endif
}
} // namespace usage::fleet
