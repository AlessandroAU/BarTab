#include "fleet/cache.hpp"
#include <algorithm>
#include <limits>

namespace usage::fleet {
namespace {
using Json = nlohmann::json;
bool fields(const Json& object, std::initializer_list<std::string_view> names) {
    if (!object.is_object())
        return false;
    for (auto it = object.begin(); it != object.end(); ++it)
        if (std::find(names.begin(), names.end(), it.key()) == names.end())
            return false;
    return true;
}
bool integer(const Json& obj, const char* key, std::int64_t low,
             std::int64_t high = std::numeric_limits<std::int64_t>::max()) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number_integer())
        return false;
    if (it->is_number_unsigned() && it->get<std::uint64_t>() > static_cast<std::uint64_t>(high))
        return false;
    const auto value = it->get<std::int64_t>();
    return value >= low && value <= high;
}
bool bounded_details(const Json& value, int depth = 0) {
    if (depth > 12)
        return false;
    if (value.is_structured())
        for (const auto& child : value)
            if (!bounded_details(child, depth + 1))
                return false;
    return true;
}
} // namespace
bool valid_resets(const Json& summary) {
    if (!fields(summary, {"available_count", "credits"}) || summary.empty() ||
        (summary.contains("available_count") && !integer(summary, "available_count", 0, 2147483647)))
        return false;
    if (!summary.contains("credits"))
        return true;
    const auto& credits = summary["credits"];
    if (!credits.is_array())
        return false;
    for (const auto& c : credits) {
        if (!fields(c, {"type", "status", "title", "description", "granted_at", "expires_at"}))
            return false;
        for (const auto* key : {"type", "status", "title", "description"})
            if (c.contains(key) && !c[key].is_string())
                return false;
        if ((c.contains("granted_at") && !integer(c, "granted_at", 1, 253402300799LL)) ||
            (c.contains("expires_at") && !c["expires_at"].is_null() &&
             !integer(c, "expires_at", 1, 253402300799LL)))
            return false;
    }
    return true;
}
bool valid_provider(const nlohmann::json& p) {
    if (!fields(p, {"status", "interval_seconds", "windows", "last_success_at", "plan", "credit_balance",
                    "unlimited_credits", "has_credits", "details", "details_omitted"}) ||
        !integer(p, "interval_seconds", 1, 3600) || !p.contains("status"))
        return false;
    for (const auto* key : {"plan", "credit_balance"})
        if (p.contains(key) && (!p[key].is_string() || p[key].get_ref<const std::string&>().size() > 4096))
            return false;
    for (const auto* key : {"unlimited_credits", "has_credits", "details_omitted"})
        if (p.contains(key) && !p[key].is_boolean())
            return false;
    if (p.contains("details") && (!p["details"].is_object() || !bounded_details(p["details"]) ||
                                  p["details"].dump().size() > max_snapshot))
        return false;
    const auto& status = p.at("status");
    if (status != "ok" && status != "stale")
        return (status == "pending" || status == "missing" || status == "error" || status == "disabled") &&
               !p.contains("windows") && !p.contains("last_success_at");
    if (!integer(p, "last_success_at", 1) || !p.contains("windows") || !p["windows"].is_array() ||
        p["windows"].empty())
        return false;
    for (const auto& w : p["windows"]) {
        if (!fields(w, {"label", "remaining_percent", "resets_at"}) || !w.contains("label") ||
            !w["label"].is_string() || w["label"].get_ref<const std::string&>().empty() ||
            !integer(w, "remaining_percent", 0, 100) ||
            (w.contains("resets_at") && !integer(w, "resets_at", 0)))
            return false;
    }
    return true;
}
bool Cache::publish(const std::string& id, const std::string& name, std::string_view packet,
                    Clock::time_point accepted, std::time_t now) {
    if (id.empty() || packet.size() > max_snapshot)
        return false;
    auto data = Json::parse(packet, nullptr, false);
    // Retain the withdrawal timestamp so an older in-flight publication cannot restore this account.
    const bool withdrawn = packet == withdraw_message;
    Json row{{"user_id", id}, {"last_seen_at", now}};
    bool record = true;
    if (!withdrawn) {
        if (!fields(data, {"codex", "claude", "codex_resets", "record_history"}) || !data.contains("codex") ||
            !data.contains("claude") || !valid_provider(data["codex"]) || !valid_provider(data["claude"]))
            return false;
        if (data.contains("record_history")) {
            if (!data["record_history"].is_boolean())
                return false;
            record = data["record_history"];
            data.erase("record_history");
        }
        if (data.contains("codex_resets")) {
            if (!valid_resets(data["codex_resets"]))
                return false;
            row["codex_resets"] = std::move(data["codex_resets"]);
            data.erase("codex_resets");
        }
        row["providers"] = std::move(data);
    }
    if (!name.empty())
        row["username"] = name;
    std::lock_guard lock(mutex_);
    auto previous = users_.find(id);
    if (previous != users_.end() && previous->second.accepted > accepted)
        return false;
    if (history_ && !withdrawn && record) {
        try {
            // Heartbeats publish the same provider snapshots every five seconds.
            if (previous != users_.end() && previous->second.row.contains("history_seq") &&
                previous->second.row.at("providers") == row.at("providers"))
                row["history_seq"] = previous->second.row.at("history_seq");
            else
                row["history_seq"] = history_->record(id, row.at("providers"));
            history_error_.clear();
        } catch (const std::exception& e) {
            history_error_ = e.what();
        }
    }
    users_.insert_or_assign(id, Reading{accepted, now, withdrawn ? Json(nullptr) : std::move(row)});
    return true;
}

nlohmann::json Cache::read(std::string_view id, std::time_t now) {
    Json rows = Json::array();
    std::lock_guard lock(mutex_);
    for (auto it = users_.begin(); it != users_.end();) {
        const auto& reading = it->second;
        if (now - reading.last_seen > 24 * 60 * 60) {
            it = users_.erase(it);
            continue;
        }
        if (!reading.row.is_null() && (id.empty() || id == it->first)) {
            auto row = reading.row;
            for (auto& p : row["providers"]) {
                if (p["status"] == "ok" &&
                    (now - reading.last_seen > 90 || now - p.at("last_success_at").get<std::int64_t>() >
                                                         2 * p.at("interval_seconds").get<int>() + 30))
                    p["status"] = "stale";
            }
            if (!id.empty())
                return row;
            rows.push_back(std::move(row));
        }
        ++it;
    }
    if (!id.empty())
        return nullptr;
    Json result{{"device_id", device_}, {"users", std::move(rows)}};
    if (history_)
        result["history_source"] = history_->source;
    if (!history_error_.empty())
        result["history_error"] = history_error_;
    return result;
}

void Cache::open_history(const std::filesystem::path& path) {
    try {
        history_ = std::make_unique<AgentHistory>(path);
    } catch (const std::exception& e) {
        history_error_ = e.what();
    }
}
nlohmann::json Cache::history_page(const std::string& user, std::int64_t after) {
    std::lock_guard lock(mutex_);
    const auto it = users_.find(user);
    if (!history_ || it == users_.end() || it->second.row.is_null() ||
        std::time(nullptr) - it->second.last_seen > 86400)
        return nullptr;
    return history_->page(user, after);
}
} // namespace usage::fleet
