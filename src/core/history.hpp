#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace usage {
struct WindowHistory {
    std::string provider, window;
    std::array<std::optional<int>, 24> lows{};
    int low{100}, high{};
    std::int64_t samples{}, last_at{};
};
struct LocalHistory {
    int days{};
    std::string path, error;
    std::optional<std::uintmax_t> bytes;
    std::vector<WindowHistory> windows;
};
} // namespace usage
