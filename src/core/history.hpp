#pragma once
#include <array>
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

namespace usage {
// Consecutive month numbers make December/January navigation independent of timezone and DST.
int local_month(std::time_t at);
struct HistoryMonth {
    explicit HistoryMonth(int month);
    std::string title;
    int first_weekday{}, days{}; // Monday = 0.
    std::array<std::int64_t, 32> boundaries{}; // Local midnights, including the next month's start.
};

struct HistoryDay {
    std::optional<int> burned;
    int samples{};
    int heat_level() const {
        const int used = burned.value_or(0);
        return used == 0 ? 0 : used <= 10 ? 1 : used <= 25 ? 2 : used <= 50 ? 3 : 4;
    }
};
struct WindowHistory {
    std::string provider, window;
    std::array<HistoryDay, 31> days{};
};
struct LocalHistory {
    int month{};
    std::string path, error;
    std::optional<std::uintmax_t> bytes;
    std::vector<WindowHistory> windows;
};
} // namespace usage
