#pragma once
#include "core/history.hpp"
#include <json.hpp>
#include <filesystem>
#include <mutex>

struct sqlite3;

namespace usage::fleet {
std::filesystem::path history_path(bool dashboard);
std::string current_user_id();
LocalHistory read_local_history(const std::filesystem::path& path, const std::string& user, int month,
                                std::int64_t now);
class Database {
  protected:
    explicit Database(const std::filesystem::path& path);
    ~Database();
    sqlite3* db_{};
    std::mutex mutex_;
};
class AgentHistory : private Database {
  public:
    explicit AgentHistory(const std::filesystem::path& path);
    std::string source;
    std::int64_t record(const std::string& user, const nlohmann::json& providers, bool shared = true);
    nlohmann::json page(const std::string& user, std::int64_t after);
};
class History : private Database {
  public:
    explicit History(const std::filesystem::path& path);
    std::int64_t cursor(const std::string& source, const std::string& user);
    void import(const std::string& source, const std::string& device, const std::string& user,
                const std::string& username, std::int64_t after, const nlohmann::json& page);
    nlohmann::json series();
    nlohmann::json calendar(std::int64_t id, int month, std::int64_t now);
    nlohmann::json trend(std::int64_t id, int days, std::int64_t now);
};
} // namespace usage::fleet
