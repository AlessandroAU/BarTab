#pragma once
#include "dashboard/browse.hpp"
#include "fleet/cache.hpp"
#include <condition_variable>
#include <optional>

namespace usage::dashboard {
// An agent's /v1/usage response rebuilt from its validated fields alone, or null
// when it is invalid. Extended provider details are preserved after bounded
// validation; unrelated envelope fields are dropped.
nlohmann::json usage_response(const nlohmann::json& value);
class Fleet {
  public:
    explicit Fleet(fleet::History& history) : history_(history) {}
    void observe(Endpoint endpoint);
    void discovery_status(std::string error);
    void poll_agents(const std::atomic<bool>& stopping);
    nlohmann::json snapshot();

  private:
    struct Machine {
        Endpoint endpoint{};
        fleet::Clock::time_point seen{}, next_poll{};
        std::time_t last_seen{}, last_poll{}, last_success{};
        bool fetching{};
        std::string error, server_id, history_error;
        nlohmann::json usage;
    };
    std::map<std::string, Machine> machines_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string discovery_error_;
    fleet::History& history_;
    std::optional<Endpoint> next(const std::atomic<bool>& stopping);
};
} // namespace usage::dashboard
