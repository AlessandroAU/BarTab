#include "core/codex.hpp"
#include <json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace usage {
AccountUsage parse_codex_limits(std::string_view source) {
    const auto root = nlohmann::json::parse(source);
    const nlohmann::json* bucket = nullptr;
    if (root.contains("rateLimitsByLimitId") && root["rateLimitsByLimitId"].is_object()) {
        const auto& buckets = root["rateLimitsByLimitId"];
        if (buckets.contains("codex") && buckets["codex"].is_object())
            bucket = &buckets["codex"];
    }
    if (!bucket && root.contains("rateLimits") && root["rateLimits"].is_object()) {
        const auto& legacy = root["rateLimits"];
        if (!legacy.contains("limitId") || legacy["limitId"].is_null() || legacy["limitId"] == "codex")
            bucket = &legacy;
    }
    if (!bucket)
        throw std::runtime_error("No Codex allowance available");
    AccountUsage result;
    result.usage_details = root.dump();
    if (bucket->contains("planType") && (*bucket)["planType"].is_string())
        result.plan = (*bucket)["planType"].get<std::string>();
    if (bucket->contains("credits") && (*bucket)["credits"].is_object()) {
        const auto& credits = (*bucket)["credits"];
        if (credits.contains("balance") && credits["balance"].is_string())
            result.credit_balance = credits["balance"].get<std::string>();
        if (credits.contains("unlimited") && credits["unlimited"].is_boolean())
            result.unlimited_credits = credits["unlimited"].get<bool>();
        if (credits.contains("hasCredits") && credits["hasCredits"].is_boolean())
            result.has_credits = credits["hasCredits"].get<bool>();
    }
    if (root.contains("rateLimitResetCredits") && root["rateLimitResetCredits"].is_object()) {
        const auto& resets = root["rateLimitResetCredits"];
        if (resets.contains("availableCount") && resets["availableCount"].is_number_integer()) {
            const auto count = resets["availableCount"].get<std::int64_t>();
            if (count >= 0 && count <= 2147483647)
                result.available_resets = static_cast<int>(count);
        }
        if (resets.contains("credits") && resets["credits"].is_array()) {
            auto& credits = result.reset_credits.emplace();
            for (const auto& entry : resets["credits"]) {
                if (!entry.is_object())
                    continue;
                auto text = [&](const char* key) -> std::string {
                    const auto it = entry.find(key);
                    return it != entry.end() && it->is_string() ? it->get<std::string>() : "";
                };
                auto date = [&](const char* key) -> std::optional<std::int64_t> {
                    const auto it = entry.find(key);
                    if (it != entry.end() && it->is_number_integer() && *it > 0 && *it <= 253402300799LL)
                        return it->get<std::int64_t>();
                    return {};
                };
                ResetCredit credit{text("status"),      text("resetType"), text("title"),
                                   text("description"), date("grantedAt"), date("expiresAt")};
                if (entry.contains("expiresAt") && entry["expiresAt"].is_null())
                    credit.expires_at = 0;
                credits.push_back(std::move(credit));
            }
        }
    }
    for (const char* key : {"primary", "secondary"}) {
        if (!bucket->contains(key) || (*bucket)[key].is_null())
            continue;
        const auto& window = (*bucket)[key];
        if (!window.contains("usedPercent") || !window["usedPercent"].is_number())
            throw std::runtime_error("Invalid allowance percentage");
        const double used = window["usedPercent"].get<double>();
        if (!std::isfinite(used))
            throw std::runtime_error("Invalid allowance percentage");
        const int minutes =
            window.contains("windowDurationMins") && window["windowDurationMins"].is_number_integer()
                ? window["windowDurationMins"].get<int>()
                : 0;
        const std::string label = minutes == 10080                   ? "Weekly"
                                  : minutes > 0 && minutes % 60 == 0 ? std::to_string(minutes / 60) + " hour"
                                  : minutes > 0                      ? std::to_string(minutes) + " min"
                                  : key == std::string("primary")    ? "Primary"
                                                                     : "Secondary";
        const auto reset = window.contains("resetsAt") && window["resetsAt"].is_number_integer()
                               ? window["resetsAt"].get<std::int64_t>()
                               : 0;
        result.windows.push_back(
            {label, static_cast<int>(std::lround(100 - std::clamp(used, 0.0, 100.0))), reset});
    }
    if (result.windows.empty())
        throw std::runtime_error("No allowance windows available");
    result.updated = std::time(nullptr);
    return result;
}
} // namespace usage
