#include "core/history.hpp"
#include <stdexcept>

namespace usage {
int local_month(std::time_t at) {
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &at))
#else
    if (!localtime_r(&at, &local))
#endif
        throw std::runtime_error("Invalid history date");
    return (local.tm_year + 1900) * 12 + local.tm_mon;
}

HistoryMonth::HistoryMonth(int month) {
    std::tm date{};
    date.tm_year = month / 12 - 1900;
    date.tm_mon = month % 12;
    for (int i = 0; i <= 31; ++i) {
        date.tm_mday = i + 1;
        date.tm_hour = 0;
        date.tm_isdst = -1;
        boundaries[i] = std::mktime(&date);
        if (boundaries[i] == -1)
            throw std::runtime_error("Invalid history month");
        if (date.tm_mon != month % 12) {
            days = i;
            break;
        }
        if (i == 0) {
            first_weekday = (date.tm_wday + 6) % 7;
            char name[64]{};
            std::strftime(name, sizeof(name), "%B %Y", &date);
            title = name;
        }
    }
}
} // namespace usage
