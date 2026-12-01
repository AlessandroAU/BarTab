#pragma once
#include <json.hpp>
#include <filesystem>
#include <mutex>

struct sqlite3;

namespace usage::fleet {
std::filesystem::path history_path(bool dashboard);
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
    std::int64_t record(const std::string& user, const nlohmann::json& providers);
    nlohmann::json page(const std::string& user, std::int64_t after);
};
class History : private Database {
  public:
    explicit History(const std::filesystem::path& path);
    std::int64_t cursor(const std::string& source, const std::string& user);
    void import(const std::string& source, const std::string& device, const std::string& user,
                const std::string& username, std::int64_t after, const nlohmann::json& page);
    nlohmann::json series();
    nlohmann::json trend(std::int64_t id, int days, std::int64_t now);
};
} // namespace usage::fleet
