#include "host/fleet.hpp"
#include <json.hpp>
#include <algorithm>
#include <limits>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <sys/socket.h>
#include "fleet/unix_address.hpp"
#include <unistd.h>
#endif

namespace usage::host {
namespace {
using Json = nlohmann::json;
Json provider(const AccountUsage& account, bool enabled, int interval, bool paused) {
    Json result{{"status", "disabled"}, {"interval_seconds", interval}};
    if (!enabled)
        return result;
    if (!account.installed) {
        result["status"] = "missing";
        return result;
    }
    if (account.updated && !account.windows.empty()) {
        result["status"] = account.error.empty() && !paused ? "ok" : "stale";
        result["last_success_at"] = account.updated;
        auto& windows = result["windows"] = Json::array();
        for (const auto& window : account.windows) {
            Json entry{{"label", window.label}, {"remaining_percent", window.remaining}};
            if (window.resets_at > 0)
                entry["resets_at"] = window.resets_at;
            windows.push_back(std::move(entry));
        }
    } else {
        result["status"] = account.error.empty() ? "pending" : "error";
    }
    return result;
}
} // namespace

std::string usage_snapshot(const Usage& usage, int codex_interval, int claude_interval, bool paused,
                           bool record_history) {
    Json providers{{"codex", provider(usage.codex, usage.codex_enabled, codex_interval, paused)},
                   {"claude", provider(usage.claude, usage.claude_enabled, claude_interval, paused)}};
    const auto& codex = usage.codex;
    if (!record_history)
        providers["record_history"] = false;
    // Keep the normalized allowances and reset schedule even if optional details exceed IPC capacity.
    for (const auto& [key, account] : {std::pair{"codex", &usage.codex}, std::pair{"claude", &usage.claude}}) {
        auto& p = providers[key];
        if (!p.contains("last_success_at"))
            continue;
        p["plan"] = account->plan;
        p["credit_balance"] = account->credit_balance;
        p["unlimited_credits"] = account->unlimited_credits;
        if (account->has_credits)
            p["has_credits"] = *account->has_credits;
        for (const auto& [field, value] : {std::pair{"account", &account->account_details},
                                          std::pair{"usage", &account->usage_details}}) {
            if (value->empty())
                continue;
            auto details = Json::parse(*value, nullptr, false);
            if (!details.is_object())
                continue;
            p["details"][field] = std::move(details);
            if (providers.dump(-1, ' ', false, Json::error_handler_t::replace).size() + 1 > fleet::max_snapshot - 1024) {
                p["details"].erase(field);
                p["details_omitted"] = true;
            }
        }
    }
    if (usage.codex_enabled && codex.installed && codex.updated && !codex.windows.empty() &&
        (codex.available_resets || codex.reset_credits)) {
        auto& summary = providers["codex_resets"] = Json::object();
        if (codex.available_resets)
            summary["available_count"] = *codex.available_resets;
        if (codex.reset_credits) {
            auto& details = summary["credits"] = Json::array();
            // Preserve the soonest available expiry if the list exceeds the local packet budget.
            std::vector<const ResetCredit*> ordered;
            for (const auto& credit : *codex.reset_credits)
                ordered.push_back(&credit);
            const auto now = std::time(nullptr);
            auto priority = [now](const ResetCredit* c) {
                return c->status == "available" && c->expires_at && *c->expires_at > now
                           ? *c->expires_at
                           : std::numeric_limits<std::int64_t>::max();
            };
            std::stable_sort(ordered.begin(), ordered.end(),
                             [&](auto a, auto b) { return priority(a) < priority(b); });
            auto size = providers.dump(-1, ' ', false, Json::error_handler_t::replace).size() + 1;
            for (const auto* c : ordered) {
                Json item{{"status", c->status}, {"type", c->type}};
                if (c->granted_at)
                    item["granted_at"] = *c->granted_at;
                if (c->expires_at)
                    item["expires_at"] = *c->expires_at ? Json(*c->expires_at) : Json(nullptr);
                if (!c->title.empty())
                    item["title"] = c->title;
                if (!c->description.empty())
                    item["description"] = c->description;
                auto bytes = item.dump(-1, ' ', false, Json::error_handler_t::replace).size() + 1;
                if (size + bytes > fleet::max_snapshot) {
                    item.erase("description");
                    item.erase("title");
                    bytes = item.dump().size() + 1;
                }
                if (size + bytes > fleet::max_snapshot)
                    break;
                size += bytes;
                details.push_back(std::move(item));
            }
        }
    }
    return providers.dump(-1, ' ', false, Json::error_handler_t::replace);
}

bool send_usage_message(std::string_view packet, const std::filesystem::path& endpoint) {
    const auto message = std::string(packet) + '\n';
    if (message.size() > fleet::max_snapshot)
        return false;
#ifdef _WIN32
    // Identification lets the server read our SID without acting as this user.
    HANDLE pipe = CreateFileW(endpoint.c_str(), FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, nullptr,
                              OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE)
        return false;
    DWORD mode = PIPE_NOWAIT, written{};
    const bool sent =
        SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr) &&
        WriteFile(pipe, message.data(), static_cast<DWORD>(message.size()), &written, nullptr) &&
        written == message.size();
    CloseHandle(pipe);
    return sent;
#elif defined(__linux__)
    fleet::UnixAddress address(endpoint);
    if (!address.length)
        return false;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;
    const bool sent =
        connect(fd, reinterpret_cast<sockaddr*>(&address.addr), address.length) == 0 &&
        send(fd, message.data(), message.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(message.size());
    close(fd);
    return sent;
#else
    (void)endpoint;
    return false;
#endif
}
} // namespace usage::host
