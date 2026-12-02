#include "dashboard/fleet.hpp"
#include <httplib.h>

namespace usage::dashboard {
namespace {
using namespace std::chrono_literals;
using fleet::Clock;
using Json = nlohmann::json;
constexpr auto discovery_timeout = 20s;

} // namespace

Json usage_response(const Json& value) {
    auto text = [](const Json& object, const char* key) {
        const auto it = object.find(key);
        return it != object.end() && it->is_string();
    };
    if (!value.is_object() || !text(value, "device_id") || !value.contains("users") ||
        !value["users"].is_array())
        return nullptr;
    Json users = Json::array();
    for (const auto& u : value["users"]) {
        if (!u.is_object() || !text(u, "user_id") || (u.contains("username") && !text(u, "username")) ||
            !u.contains("last_seen_at") || !u["last_seen_at"].is_number_integer() || !u.contains("providers") ||
            !u["providers"].is_object())
            return nullptr;
        if (u.contains("codex_resets") && !fleet::valid_resets(u["codex_resets"]))
            return nullptr;
        const auto& p = u["providers"];
        if (!p.contains("codex") || !p.contains("claude") || !fleet::valid_provider(p["codex"]) ||
            !fleet::valid_provider(p["claude"]))
            return nullptr;
        Json user{{"user_id", u["user_id"]},
                  {"last_seen_at", u["last_seen_at"]},
                  {"providers", {{"codex", p["codex"]}, {"claude", p["claude"]}}}};
        if (u.contains("username"))
            user["username"] = u["username"];
        if (u.contains("codex_resets"))
            user["codex_resets"] = u["codex_resets"];
        if (u.contains("history_seq") && u["history_seq"].is_number_integer())
            user["history_seq"] = u["history_seq"];
        users.push_back(std::move(user));
    }
    Json result{{"device_id", value["device_id"]}, {"users", std::move(users)}};
    for (const char* key : {"history_source", "history_error"})
        if (text(value, key))
            result[key] = value[key];
    return result;
}

namespace {
std::string fetch(const Endpoint& endpoint, Json& data, std::string& server_id) {
    httplib::Client client(endpoint.address, endpoint.port);
    client.set_connection_timeout(2s);
    client.set_read_timeout(2s);
    client.set_max_timeout(4s);
    client.set_follow_location(false);
    client.set_payload_max_length(8 * 1024 * 1024);
    auto response = client.Get("/v1/usage");
    if (!response)
        return httplib::to_string(response.error());
    if (response->status != 200)
        return "HTTP " + std::to_string(response->status);
    // Only validated fields are kept: the snapshot is later copied and serialized
    // recursively, so provider details must pass the bounded nesting validation.
    auto json = usage_response(Json::parse(response->body, nullptr, false));
    if (json.is_null())
        return "Invalid usage response";
    server_id = response->get_header_value("X-BarTab-Instance");
    data = std::move(json);
    return {};
}

std::string sync_history(const Endpoint& endpoint, const Json& data, fleet::History& history,
                         const std::atomic<bool>& stopping) {
    const auto source = data.value("history_source", std::string{});
    auto error = data.value("history_error", std::string{});
    if (source.empty())
        return error; // Older agents still serve live usage.
    if (source.size() != 32 || source.find_first_not_of("0123456789abcdef") != std::string::npos)
        return "Invalid history source";
    httplib::Client client(endpoint.address, endpoint.port);
    client.set_connection_timeout(2s);
    client.set_read_timeout(2s);
    client.set_max_timeout(4s);
    client.set_payload_max_length(8 * 1024 * 1024);
    for (const auto& account : data.at("users")) {
        const auto& user = account.at("user_id").get_ref<const std::string&>();
        try {
            auto after = history.cursor(source, user);
            if (account.value<std::int64_t>("history_seq", -1) == after)
                continue;
            for (int page = 0; page < 4 && !stopping; ++page) {
                auto res = client.Get("/v1/users/" + httplib::encode_path_component(user) +
                                      "/history?after=" + std::to_string(after));
                if (!res || res->status != 200) {
                    error = "Could not fetch account history";
                    break;
                }
                auto batch = Json::parse(res->body);
                history.import(source, data.at("device_id"), user, account.value("username", user), after,
                               batch);
                if (batch.at("rows").size() < 256)
                    break;
                after = batch.at("rows").back().at("seq").get<std::int64_t>();
            }
        } catch (const std::exception& e) {
            error = e.what();
        }
        if (stopping)
            break;
    }
    return error;
}
} // namespace

void Fleet::observe(Endpoint endpoint) {
    std::lock_guard lock(mutex_);
    auto& machine = machines_[endpoint.authority()];
    if (machine.endpoint.instance != endpoint.instance) {
        machine = {};
        machine.endpoint = std::move(endpoint);
    }
    machine.seen = Clock::now();
    machine.last_seen = std::time(nullptr);
    changed_.notify_all();
}
void Fleet::discovery_status(std::string error) {
    std::lock_guard lock(mutex_);
    discovery_error_ = std::move(error);
    const auto now = Clock::now();
    for (auto it = machines_.begin(); it != machines_.end();) {
        if (!it->second.fetching && now - it->second.seen > 10min)
            it = machines_.erase(it);
        else
            ++it;
    }
}
std::optional<Endpoint> Fleet::next(const std::atomic<bool>& stopping) {
    std::unique_lock lock(mutex_);
    while (!stopping) {
        const auto now = Clock::now();
        Machine* first = nullptr;
        for (auto& pair : machines_) {
            auto& m = pair.second;
            if (!m.fetching && now - m.seen < discovery_timeout && m.next_poll <= now &&
                (!first || m.next_poll < first->next_poll))
                first = &m;
        }
        if (first) {
            first->fetching = true;
            return first->endpoint;
        }
        changed_.wait_for(lock, 500ms);
    }
    return {};
}
void Fleet::poll_agents(const std::atomic<bool>& stopping) {
    while (auto endpoint = next(stopping)) {
        Json data;
        std::string error, server_id;
        try {
            error = fetch(*endpoint, data, server_id);
        } catch (const std::exception& e) {
            error = e.what();
        }
        std::string history_error;
        if (error.empty()) {
            try {
                history_error = sync_history(*endpoint, data, history_, stopping);
            } catch (const std::exception& e) {
                history_error = e.what();
            }
        }
        std::lock_guard lock(mutex_);
        auto it = machines_.find(endpoint->authority());
        if (it == machines_.end() || it->second.endpoint.instance != endpoint->instance)
            continue;
        auto& m = it->second;
        m.fetching = false;
        m.next_poll = Clock::now() + 10s;
        m.last_poll = std::time(nullptr);
        m.error = std::move(error);
        if (m.error.empty()) {
            m.server_id = std::move(server_id);
            m.history_error = std::move(history_error);
            m.usage = std::move(data);
            m.last_success = m.last_poll;
        }
    }
}
Json Fleet::snapshot() {
    std::lock_guard lock(mutex_);
    Json machines = Json::array();
    const auto now = Clock::now();
    // Prefer a responding address over a stale alias of the same server.
    std::map<std::string, const Machine*> distinct;
    const auto rank = [&](const Machine& m) {
        return std::make_tuple(now - m.seen < discovery_timeout, m.error.empty(), m.last_success);
    };
    for (const auto& [authority, m] : machines_) {
        const auto key = m.server_id.empty() ? authority : m.endpoint.instance + "/" + m.server_id;
        auto& best = distinct[key];
        if (!best || rank(m) > rank(*best))
            best = &m;
    }
    for (const auto& entry : distinct) {
        const auto& m = *entry.second;
        const auto authority = m.endpoint.authority();
        const char* status = now - m.seen >= discovery_timeout ? "offline"
                             : !m.error.empty()                ? "unreachable"
                             : m.last_success                  ? "online"
                                                               : "connecting";
        machines.push_back({{"endpoint", authority},
                            {"instance", m.endpoint.instance},
                            {"status", status},
                            {"last_seen_at", m.last_seen},
                            {"last_poll_at", m.last_poll},
                            {"last_success_at", m.last_success},
                            {"error", m.error},
                            {"history_error", m.history_error},
                            {"usage", m.usage}});
    }
    return {{"machines", std::move(machines)}, {"discovery_error", discovery_error_}};
}
} // namespace usage::dashboard
