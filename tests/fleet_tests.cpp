#include "fleet/cache.hpp"
#include "fleet/http.hpp"
#include "fleet/platform.hpp"
#include "fleet/peer.hpp"
#include "host/fleet.hpp"
#include "dashboard/fleet.hpp"
#include <future>
#include <iostream>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#include <sddl.h>
#else
#include <unistd.h>
#endif

namespace {
using namespace usage;
using namespace usage::fleet;
using namespace std::chrono_literals;
void check(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void cache_tests() {
    Cache cache("lab-12");
    Usage usage;
    usage.codex.updated = std::time(nullptr);
    usage.codex.windows = {{"Weekly", 42, 1800000000}};
    usage.codex.available_resets = 3;
    usage.codex.account_details = R"({"userId":"user-1","account":{"type":"chatgpt","email":"member@example.com","workspaceName":"Team"}})";
    usage.codex.usage_details = R"({"rateLimits":{"planType":"pro"},"futureUsageField":42})";
    usage.codex.reset_credits =
        std::vector<ResetCredit>{{"available", "codexRateLimits", "Grant", "", 1700000000, 1800000000},
                                 {"available", "unknown", "", "", {}, 0}};
    auto snapshot = host::usage_snapshot(usage, 60, 60, false);
    check(cache.publish("test", "", snapshot, Clock::now()), "earned resets accepted");
    auto row = cache.read("test");
    check(row["providers"]["codex"]["details"]["account"]["userId"] == "user-1" &&
              row["providers"]["codex"]["details"]["usage"]["futureUsageField"] == 42,
          "Account identity and extensible usage details survive IPC");
    auto dashboard = usage::dashboard::usage_response(cache.read());
    check(dashboard["users"][0]["providers"]["codex"]["details"] == row["providers"]["codex"]["details"],
          "Dashboard preserves provider details");
    check(row["codex_resets"]["available_count"] == 3 &&
              row["codex_resets"]["credits"][0]["expires_at"] == 1800000000 &&
              row["codex_resets"]["credits"][1]["expires_at"].is_null() && row["providers"].size() == 2,
          "credit details survive publication");
    check(!valid_resets({{"credits", {{{"expires_at", "tomorrow"}}}}}), "invalid credit expiry");
    usage.codex.reset_credits->front().description.assign(max_snapshot, 'x');
    check(host::usage_snapshot(usage, 60, 60, false).size() < max_snapshot,
          "long credit description preserves usage");
    usage.codex.usage_details = nlohmann::json{{"large", std::string(max_snapshot, 'x')}}.dump();
    const auto bounded = host::usage_snapshot(usage, 60, 60, false);
    check(bounded.size() < max_snapshot && cache.publish("test", "", bounded, Clock::now()),
          "Oversized extended responses preserve a valid publication");
    check(cache.read("test")["providers"]["codex"]["details_omitted"] == true,
          "Omitted extended response is explicit");
    usage.codex_enabled = false;
    check(!nlohmann::json::parse(host::usage_snapshot(usage, 60, 60, false))["codex"].contains("details"),
          "Disabled providers do not publish identity");
    usage.codex_enabled = true;
    cache.publish("test", "", withdraw_message, Clock::now());
    auto accepted = Clock::now();
    const std::time_t now = 1800000000;
    nlohmann::json values = {{"codex",
                              {{"status", "ok"},
                               {"interval_seconds", 60},
                               {"last_success_at", now},
                               {"windows", {{{"label", "Weekly"}, {"remaining_percent", 0}}}}}},
                             {"claude", {{"status", "disabled"}, {"interval_seconds", 60}}}};
    std::string packet = values.dump();
    check(cache.publish("1002", "alice", packet, accepted, now), "valid packet");
    check(cache.publish("1001", "bob", packet, accepted, now), "second user");
    check(!cache.publish("1002", "alice", packet, accepted - 1s, now), "out of order");
    values["user_id"] = "1001";
    check(!cache.publish("1002", "alice", values.dump(), accepted, now), "untrusted user ID");
    values.erase("user_id");
    values["codex"]["windows"][0]["remaining_percent"] = 101;
    check(!cache.publish("1002", "alice", values.dump(), accepted, now), "invalid allowance");
    check(cache.read("missing", now).is_null(), "missing user");
    auto all = cache.read({}, now);
    check(all["device_id"] == "lab-12" && all["users"].size() == 2 && all["users"][0]["user_id"] == "1001",
          "machine response and ordering");
    check(cache.read("1002", now + 30)["providers"]["codex"]["status"] == "ok", "fresh reading");
    check(cache.read("1002", now + 91)["providers"]["codex"]["status"] == "stale", "expired heartbeat");
    check(cache.publish("1002", "alice", packet, accepted + 200s, now + 200), "heartbeat");
    auto old = cache.read("1002", now + 200)["providers"]["codex"];
    check(old["status"] == "stale" && old["last_success_at"] == now, "old provider reading");
    check(cache.publish("1002", "alice", withdraw_message, accepted + 201s, now + 201), "opt out");
    check(cache.read("1002", now + 201).is_null() && cache.read({}, now + 201)["users"].size() == 1 &&
              cache.read("1001", now + 201)["user_id"] == "1001",
          "opt-out withdraws only that user");
    check(!cache.publish("1002", "alice", packet, accepted + 200s, now + 201),
          "late reading stays withdrawn");
    check(cache.publish("1002", "alice", packet, accepted + 202s, now + 202), "opt back in");
    check(cache.read({}, now + 86401)["users"].size() == 1, "expiry");
}

void history_tests() {
    AgentHistory agent(":memory:");
    History mirror(":memory:");
    const auto now = std::time(nullptr);
    nlohmann::json providers = {{"codex", {{"status","ok"}, {"last_success_at",now-10},
                                          {"windows", {{{"label","Weekly"},{"remaining_percent",0}}}}}}};
    agent.record("alice", providers);
    agent.record("alice", providers);
    providers["codex"]["last_success_at"] = now;
    providers["codex"]["windows"][0]["remaining_percent"] = 100;
    providers["codex"]["status"] = "stale";
    agent.record("alice", providers);
    check(agent.page("alice",0)["rows"].size() == 1, "skip stale readings and repeated heartbeats");
    providers["codex"]["status"] = "ok";
    agent.record("alice", providers);
    agent.record("bob", providers);
    auto page = agent.page("alice", 0);
    check(page["rows"].size() == 2, "account-scoped journal");
    auto invalid = page;
    invalid["rows"][1]["remaining_percent"] = 101;
    bool failed = false;
    try {
        mirror.import(agent.source, "lab", "alice", "Alice", 0, invalid);
    } catch (const std::runtime_error&) {
        failed = true;
    }
    check(failed && mirror.cursor(agent.source, "alice") == 0 && mirror.series().empty(),
          "failed import rolls back readings and cursor together");
    mirror.import(agent.source, "lab", "alice", "Alice", 0, page);
    mirror.import(agent.source, "lab", "alice", "Alice", 0, page);
    const auto series = mirror.series();
    auto buckets = mirror.trend(series.at(0).at("id"), 1, now)["buckets"];
    check(series.size() == 1 && buckets.size() == 1 && buckets[0]["min"] == 0 &&
              buckets[0]["max"] == 100 && buckets[0]["count"] == 2,
          "replayed pages preserve exact observed range and count");
}

void local_history_tests() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("bartab-history-" + std::to_string(Clock::now().time_since_epoch().count()) + ".db");
    const int month = 2024 * 12 + 1; // February 2024 starts on Thursday and includes a leap day.
    const usage::HistoryMonth february(month);
    check(february.days == 29 && february.first_weekday == 3, "Leap month calendar layout");
    const auto start = february.boundaries[0], now = february.boundaries[14] + 3600;
    const auto user = current_user_id();
    const auto empty = read_local_history(path, user, month, now);
    check(empty.bytes == 0 && empty.windows.empty() && !std::filesystem::exists(path),
          "Viewing an empty archive does not create a database");
    {
        AgentHistory archive(path);
        Cache host("lab");
        host.open_history(path);
        nlohmann::json provider = {{"status", "ok"},
                                   {"interval_seconds", 60},
                                   {"last_success_at", start - 60},
                                   {"windows", {{{"label", "Weekly"}, {"remaining_percent", 90}}}}};
        archive.record(user, {{"codex", provider}}, false);
        provider["last_success_at"] = now;
        provider["windows"][0]["remaining_percent"] = 42;
        archive.record(user, {{"codex", provider}}, true);
        archive.record(user, {{"codex", provider}}, false);
        archive.record("other", {{"codex", provider}}, false);
        check(archive.page(user, 0)["rows"].size() == 1, "Private readings stay out of LAN history");
        provider["last_success_at"] = now - 1;
        nlohmann::json stopped = {{"record_history", false},
                                  {"codex", provider},
                                  {"claude", {{"status", "disabled"}, {"interval_seconds", 60}}}};
        stopped["codex"]["last_success_at"] = std::time(nullptr);
        check(host.publish(user, "", stopped.dump(), Clock::now()) &&
                  host.read(user)["providers"]["codex"]["status"] == "ok" &&
                  host.history_page(user, 0)["rows"].size() == 1,
              "Pausing history keeps live sharing and existing records");
        const auto shared = archive.page(user, 0);
        archive.record(user, {{"codex", provider}}, false); // Out-of-order private reading.
        const auto report = read_local_history(path, user, month, now);
        auto wal = path;
        wal += "-wal";
        check(report.error.empty() &&
                  report.bytes == std::filesystem::file_size(path) + std::filesystem::file_size(wal) &&
                  report.windows.size() == 1 && report.windows[0].days[14].samples == 2 &&
                  report.windows[0].days[14].burned == 48 && !report.windows[0].days[13].burned,
              "Daily usage includes the prior month's baseline and deduplicates private and shared copies");

        History mirror(":memory:");
        mirror.import(archive.source, "lab", user, "alice", 0, shared);
        auto calendar = mirror.calendar(1, month, now);
        check(calendar["days"].size() == 29 && calendar["days"][14]["burned"].is_null() &&
                  calendar["days"][14]["samples"] == 1 && calendar["days"][15]["future"] == true,
              "First observation is a baseline and future days are distinct");
        for (int i = 1; i <= 3; ++i) {
            provider["last_success_at"] = now + i * 60;
            provider["windows"][0]["remaining_percent"] = i == 1 ? 32 : i == 2 ? 15 : 5;
            provider["windows"][0]["resets_at"] = now + (i + 1) * 60;
            archive.record(user, {{"codex", provider}});
        }
        provider["last_success_at"] = february.boundaries[15];
        archive.record(user, {{"codex", provider}});
        provider["last_success_at"] = february.boundaries[15] + 60;
        archive.record(user, {{"codex", provider}});
        const auto after = mirror.cursor(archive.source, user);
        mirror.import(archive.source, "lab", user, "alice", after, archive.page(user, after));
        calendar = mirror.calendar(1, month, february.boundaries[16]);
        check(calendar["days"][14]["burned"] == 190 && calendar["days"][14]["samples"] == 4 &&
                  calendar["days"][15]["burned"] == 0,
              "Daily burn accumulates across resets and can exceed one full allowance");
        const auto local = read_local_history(path, user, month, february.boundaries[16]);
        check(local.windows[0].days[14].burned == 238 && local.windows[0].days[15].burned == 0,
              "Desktop calendar uses the same reset accounting with its private baseline");
        check(read_local_history(path, user, month + 1, now).windows.empty(), "Month without readings is empty");
    }
    std::filesystem::remove(path);
}

void check_http(Cache& cache, const std::string& id) {
    httplib::Server http;
    configure_http(http, cache);
    const int port = http.bind_to_any_port("127.0.0.1");
    check(port > 0, "HTTP bind");
    auto serving = std::async(std::launch::async, [&] { return http.listen_after_bind(); });
    struct Stop {
        httplib::Server& http;
        ~Stop() {
            http.stop();
        }
    } stop{http};
    http.wait_until_ready();
    httplib::Client reader("127.0.0.1", port);
    auto all = reader.Get("/v1/usage");
    check(all && all->status == 200 && all->get_header_value("Cache-Control") == "no-store" &&
              nlohmann::json::parse(all->body)["users"][0]["user_id"] == id,
          "HTTP machine response");
    auto one = reader.Get("/v1/users/" + id + "/usage");
    check(one && one->status == 200 &&
              nlohmann::json::parse(one->body)["providers"]["codex"]["windows"][0]["remaining_percent"] == 37,
          "HTTP account response");
    auto missing = reader.Get("/v1/users/unknown/usage");
    auto write = reader.Post("/v1/usage", "{}", "application/json");
    check(missing && missing->status == 404 && write && write->status == 405, "HTTP route restrictions");
}
void publisher_test() {
    Cache cache("localhost");
    std::atomic<bool> done{};
#ifdef _WIN32
    auto path =
        std::filesystem::path(LR"(\\.\pipe\BarTab.Fleet.test.)" + std::to_wstring(GetCurrentProcessId()));
    HANDLE token{};
    check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != FALSE, "process token");
    DWORD size{};
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> bytes(size);
    check(GetTokenInformation(token, TokenUser, bytes.data(), size, &size) != FALSE, "token user");
    CloseHandle(token);
    char* sid{};
    check(ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid, &sid) != FALSE,
          "SID");
    std::string id(sid);
    LocalFree(sid);
#else
    auto dir = std::filesystem::temp_directory_path() / ("bartab-fleet-" + std::to_string(getpid()));
    check(std::filesystem::create_directory(dir), "test runtime directory");
    const auto path = dir / "usage.sock";
    auto id = std::to_string(getuid());
#endif
    auto server = std::async(std::launch::async, [&] { serve_publishers(cache, done, path); });
    struct Stop {
        std::atomic<bool>& done;
        ~Stop() {
            done = true;
        }
    } stop{done};
    Usage usage;
    usage.codex.windows = {{"Weekly", 37, 0}};
    usage.codex.updated = std::time(nullptr);
    usage.claude_enabled = false;
    nlohmann::json row;
    for (int i = 0; i < 100 && row.is_null(); ++i) {
        host::send_usage_message(host::usage_snapshot(usage, 60, 60, false), path);
        std::this_thread::sleep_for(25ms);
        row = cache.read(id);
        if (server.wait_for(0s) == std::future_status::ready)
            break;
    }
    check(!row.is_null() && row["user_id"] == id &&
              row["providers"]["codex"]["windows"][0]["remaining_percent"] == 37 &&
              row["providers"]["claude"]["status"] == "disabled",
          "native publication and OS identity");
    check_http(cache, id);
    for (int i = 0; i < 100 && !cache.read(id).is_null(); ++i) {
        host::send_usage_message(withdraw_message, path);
        std::this_thread::sleep_for(25ms);
    }
    check(cache.read(id).is_null(), "opt-out retracts the authenticated local publisher");
    done = true;
    server.get();
#ifndef _WIN32
    std::filesystem::remove(dir);
#endif
}
Peer peer(const char* text) {
    sockaddr_storage storage{};
    auto* v4 = reinterpret_cast<sockaddr_in*>(&storage);
    auto* v6 = reinterpret_cast<sockaddr_in6*>(&storage);
    if (inet_pton(AF_INET, text, &v4->sin_addr) == 1)
        v4->sin_family = AF_INET;
    else if (inet_pton(AF_INET6, text, &v6->sin6_addr) == 1)
        v6->sin6_family = AF_INET6;
    return *peer_address(reinterpret_cast<const sockaddr*>(&storage));
}
bool local(const char* text) {
    sockaddr_storage storage{};
    auto* v4 = reinterpret_cast<sockaddr_in*>(&storage);
    auto* v6 = reinterpret_cast<sockaddr_in6*>(&storage);
    if (inet_pton(AF_INET, text, &v4->sin_addr) == 1)
        v4->sin_family = AF_INET;
    else if (inet_pton(AF_INET6, text, &v6->sin6_addr) == 1)
        v6->sin6_family = AF_INET6;
    return local_peer(reinterpret_cast<const sockaddr*>(&storage));
}
void peer_tests() {
    for (const char* address : {"127.0.0.1", "10.1.2.3", "172.16.0.1", "172.31.255.254", "192.168.1.20",
                                "169.254.7.7", "::1", "fe80::1", "fd12:3456::1", "::ffff:192.168.1.20"})
        check(local(address), "loopback, private and link-local peers are local");
    for (const char* address : {"8.8.8.8", "172.32.0.1", "2001:4860:4860::8888", "::ffff:8.8.8.8"})
        check(!local(address), "internet peers are refused");
    const Interface lan{"203.0.113.10", 1, false, 24}, global{"2001:db8:1:2::10", 1, true, 64};
    check(on_link(lan, peer("203.0.113.99")) && !on_link(lan, peer("203.0.114.1")) &&
              on_link(global, peer("2001:db8:1:2::99")) && !on_link(global, peer("2001:db8:1:3::1")) &&
              !on_link(lan, peer("::ffff:203.0.114.1")) && !on_link({"203.0.113.10", 1, false, 0}, peer("8.8.8.8")),
          "a public subnet is local only to machines on it");
}

void dashboard_response_tests() {
    const std::string provider = R"({"status":"disabled","interval_seconds":60})";
    const auto user = [&](const std::string& extra) {
        return R"({"device_id":"lab","history_source":"x","users":[{"user_id":"1","last_seen_at":1,"history_seq":4,)"
               R"("providers":{"codex":)" + provider + R"(,"claude":)" + provider + "}" + extra + "}]}";
    };
    // Deep nesting in an unchecked field once crashed the dashboard when it copied the snapshot.
    const std::string deep = std::string(200000, '[') + std::string(200000, ']');
    auto clean = dashboard::usage_response(nlohmann::json::parse(user(R"(,"extra":)" + deep)));
    check(!clean.is_null() && !clean["users"][0].contains("extra") && clean["users"][0]["history_seq"] == 4 &&
              clean["history_source"] == "x" && clean.dump().size() < 512,
          "unknown agent fields are dropped");
    clean = dashboard::usage_response(nlohmann::json::parse(
        R"({"device_id":"lab","users":[{"user_id":"1","last_seen_at":1,"providers":{"codex":)" + provider +
        R"(,"claude":)" + provider + R"(,"other":)" + deep + "}}]," + R"("extra":)" + deep + "}"));
    check(!clean.is_null() && clean["users"][0]["providers"].size() == 2 && !clean.contains("extra"),
          "unknown providers and top-level fields are dropped");
    check(dashboard::usage_response(nlohmann::json::parse(
              R"({"device_id":"lab","users":[{"user_id":"1","last_seen_at":1,"providers":{"codex":)" + deep +
              R"(,"claude":)" + provider + "}}]}"))
              .is_null(),
          "a nested provider is rejected");
}

} // namespace
int main() {
    try {
        peer_tests();
        dashboard_response_tests();
        cache_tests();
        history_tests();
        local_history_tests();
        publisher_test();
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
