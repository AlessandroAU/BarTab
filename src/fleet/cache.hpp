#pragma once
#include "fleet/protocol.hpp"
#include "fleet/history.hpp"
#include <memory>
#include <json.hpp>
#include <chrono>
#include <ctime>
#include <map>
#include <mutex>
#include <string_view>

namespace usage::fleet {
using Clock = std::chrono::steady_clock;
bool valid_resets(const nlohmann::json& summary);
bool valid_provider(const nlohmann::json& provider);

class Cache {
  public:
    explicit Cache(std::string device) : device_(std::move(device)) {}
    bool publish(const std::string& id, const std::string& name, std::string_view packet,
                 Clock::time_point accepted, std::time_t now = std::time(nullptr));
    // A single user, null for an unknown ID, or the entire machine for an empty ID.
    nlohmann::json read(std::string_view id = {}, std::time_t now = std::time(nullptr));
    void open_history(const std::filesystem::path& path);
    nlohmann::json history_page(const std::string& user, std::int64_t after);

  private:
    struct Reading {
        Clock::time_point accepted;
        std::time_t last_seen;
        nlohmann::json row;
    };
    std::string device_;
    std::mutex mutex_;
    std::map<std::string, Reading> users_;
    std::unique_ptr<AgentHistory> history_;
    std::string history_error_;
};
} // namespace usage::fleet
