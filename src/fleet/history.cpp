#include "fleet/history.hpp"
#ifdef _WIN32
#include <winsqlite/winsqlite3.h>
#include <windows.h>
#include <sddl.h>
#else
#include <sqlite3.h>
#include <unistd.h>
#endif
#include <cstdlib>
#include <memory>
#include <stdexcept>

namespace usage::fleet {
namespace {
void check(sqlite3* db, int result) {
    if (result != SQLITE_OK)
        throw std::runtime_error(db ? sqlite3_errmsg(db) : "Cannot allocate SQLite connection");
}
void exec(sqlite3* db, const char* sql) {
    check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}
class Statement {
  public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        check(db, sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr));
    }
    ~Statement() {
        sqlite3_finalize(stmt_);
    }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    void bind(int index, const std::string& value) {
        check(db_, sqlite3_bind_text(stmt_, index, value.data(), static_cast<int>(value.size()),
                                     SQLITE_TRANSIENT));
    }
    void bind(int index, std::int64_t value) {
        check(db_, sqlite3_bind_int64(stmt_, index, value));
    }
    void bind_null(int index) {
        check(db_, sqlite3_bind_null(stmt_, index));
    }
    bool row() {
        const auto result = sqlite3_step(stmt_);
        if (result == SQLITE_ROW)
            return true;
        if (result != SQLITE_DONE)
            check(db_, result);
        return false;
    }
    void reset() {
        check(db_, sqlite3_reset(stmt_));
    }
    std::int64_t number(int index) const {
        return sqlite3_column_int64(stmt_, index);
    }
    std::string text(int index) const {
        const auto* bytes = sqlite3_column_text(stmt_, index);
        return bytes ? std::string(reinterpret_cast<const char*>(bytes), sqlite3_column_bytes(stmt_, index))
                     : "";
    }

  private:
    sqlite3* db_;
    sqlite3_stmt* stmt_{};
};
} // namespace

std::string current_user_id() {
#ifdef _WIN32
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        throw std::runtime_error("Cannot identify the signed-in account");
    std::unique_ptr<void, decltype(&CloseHandle)> handle(token, CloseHandle);
    DWORD size{};
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<unsigned char> data(size);
    LPSTR sid{};
    if (!GetTokenInformation(token, TokenUser, data.data(), size, &size) ||
        !ConvertSidToStringSidA(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid, &sid))
        throw std::runtime_error("Cannot identify the signed-in account");
    std::unique_ptr<void, decltype(&LocalFree)> buffer(sid, LocalFree);
    return sid;
#else
    return std::to_string(getuid());
#endif
}

std::filesystem::path history_path(bool dashboard) {
    const auto filename = dashboard ? "fleet-history.sqlite3" : "usage-history.sqlite3";
#ifdef _WIN32
    auto environment = [](const wchar_t* name) {
        wchar_t* value{};
        size_t size{};
        _wdupenv_s(&value, &size, name);
        const std::unique_ptr<wchar_t, decltype(&std::free)> storage(value, std::free);
        return std::filesystem::path(value ? value : L"");
    };
    auto custom = environment(dashboard ? L"BARTAB_DASHBOARD_HISTORY" : L"BARTAB_AGENT_HISTORY");
    if (!custom.empty())
        return custom;
    const auto root = environment(L"LOCALAPPDATA");
    if (!root.empty())
        return root / L"BarTab" / filename;
#else
    const auto variable = dashboard ? "BARTAB_DASHBOARD_HISTORY" : "BARTAB_AGENT_HISTORY";
    if (const auto* custom = std::getenv(variable); custom && *custom)
        return std::filesystem::path(custom);
    const char* state = std::getenv("XDG_STATE_HOME");
    if (state && std::filesystem::path(state).is_absolute())
        return std::filesystem::path(state) / "bartab" / filename;
    const char* home = std::getenv("HOME");
    if (home && *home)
        return std::filesystem::path(home) / ".local/state/bartab" / filename;
#endif
    throw std::runtime_error("Cannot locate local history directory. Set the history database path.");
}

Database::Database(const std::filesystem::path& path) {
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path());
    try {
        const auto result = sqlite3_open_v2(path.u8string().c_str(), &db_,
                                            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        check(db_, result);
        sqlite3_busy_timeout(db_, 3000);
        exec(db_, "PRAGMA journal_mode=WAL;");
    } catch (...) {
        sqlite3_close(db_);
        throw;
    }
}
Database::~Database() {
    sqlite3_close(db_);
}

LocalHistory read_local_history(const std::filesystem::path& path, const std::string& user, int days,
                                std::int64_t now) {
    LocalHistory report;
    report.days = days;
    try {
        report.path = std::filesystem::absolute(path).u8string();
        if (!std::filesystem::exists(path)) {
            report.bytes = 0;
            return report;
        }
        const auto main_size = std::filesystem::file_size(path);
        auto wal = path;
        wal += "-wal";
        std::error_code ec;
        const auto wal_size = std::filesystem::file_size(wal, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            throw std::system_error(ec);
        report.bytes = main_size + (ec ? 0 : wal_size);
        sqlite3* raw{};
        const auto opened = sqlite3_open_v2(path.u8string().c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
        check(raw, opened);
        sqlite3_busy_timeout(raw, 1000);
        if (days != 1 && days != 7 && days != 30)
            throw std::runtime_error("Unknown history period");
        std::string sql = "SELECT provider,window,(sampled_at-?2)/?4,MIN(remaining_percent),"
                          "MAX(remaining_percent),COUNT(*),MAX(sampled_at) FROM ("
                          "SELECT provider,window,sampled_at,remaining_percent FROM journal "
                          "WHERE user_id=?1 AND sampled_at BETWEEN ?2 AND ?3";
        Statement tables(raw, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='private_readings'");
        if (tables.row())
            sql += " UNION ALL SELECT provider,window,sampled_at,remaining_percent FROM private_readings p "
                   "WHERE user_id=?1 AND sampled_at BETWEEN ?2 AND ?3 AND NOT EXISTS "
                   "(SELECT 1 FROM journal j WHERE j.user_id=p.user_id AND j.provider=p.provider "
                   "AND j.window=p.window AND j.sampled_at=p.sampled_at)";
        sql += ") GROUP BY 1,2,3 ORDER BY 1,2,3";
        Statement q(raw, sql.c_str());
        q.bind(1, user);
        q.bind(2, now - days * 86400 + 1);
        q.bind(3, now);
        q.bind(4, days * 3600);
        while (q.row()) {
            const auto provider = q.text(0), window = q.text(1);
            if (report.windows.empty() || report.windows.back().provider != provider ||
                report.windows.back().window != window) {
                report.windows.emplace_back();
                report.windows.back().provider = provider;
                report.windows.back().window = window;
            }
            auto& w = report.windows.back();
            const int low = static_cast<int>(q.number(3));
            w.lows.at(static_cast<size_t>(q.number(2))) = low;
            w.low = std::min(w.low, low);
            w.high = std::max(w.high, static_cast<int>(q.number(4)));
            w.samples += q.number(5);
            w.last_at = std::max(w.last_at, q.number(6));
        }
    } catch (const std::exception& e) {
        report.error = e.what();
    }
    return report;
}

namespace {
class Transaction {
  public:
    explicit Transaction(sqlite3* db) : db_(db) {
        exec(db_, "BEGIN IMMEDIATE");
    }
    ~Transaction() {
        if (!committed_)
            sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit() {
        exec(db_, "COMMIT");
        committed_ = true;
    }

  private:
    sqlite3* db_;
    bool committed_{};
};
} // namespace

AgentHistory::AgentHistory(const std::filesystem::path& path) : Database(path) {
    exec(db_,
         "CREATE TABLE IF NOT EXISTS identity(id INTEGER PRIMARY KEY, source TEXT NOT NULL);"
         "INSERT OR IGNORE INTO identity VALUES(1,lower(hex(randomblob(16))));"
         "CREATE TABLE IF NOT EXISTS journal(seq INTEGER PRIMARY KEY AUTOINCREMENT, user_id TEXT NOT NULL,"
         "provider TEXT NOT NULL, window TEXT NOT NULL, sampled_at INTEGER NOT NULL,"
         "remaining_percent INTEGER NOT NULL, resets_at INTEGER,"
         "UNIQUE(user_id,provider,window,sampled_at));"
         "CREATE INDEX IF NOT EXISTS journal_user_seq ON journal(user_id,seq);"
         "CREATE INDEX IF NOT EXISTS journal_user_time ON journal(user_id,sampled_at);"
         "CREATE TABLE IF NOT EXISTS private_readings(user_id TEXT NOT NULL, provider TEXT NOT NULL,"
         "window TEXT NOT NULL, sampled_at INTEGER NOT NULL, remaining_percent INTEGER NOT NULL,"
         "resets_at INTEGER, PRIMARY KEY(user_id,sampled_at,provider,window)) WITHOUT ROWID");
    Statement q(db_, "SELECT source FROM identity WHERE id=1");
    if (!q.row())
        throw std::runtime_error("Missing history identity");
    source = q.text(0);
}
std::int64_t AgentHistory::record(const std::string& user, const nlohmann::json& providers, bool shared) {
    std::lock_guard lock(mutex_);
    Transaction tx(db_);
    Statement save(
        db_, shared ? "INSERT INTO journal(user_id,provider,window,sampled_at,remaining_percent,resets_at) "
                      "SELECT ?1,?2,?3,?4,?5,?6 WHERE NOT EXISTS (SELECT 1 FROM journal "
                      "WHERE user_id=?1 AND provider=?2 AND window=?3 AND sampled_at=?4)"
                    : "INSERT OR IGNORE INTO private_readings VALUES(?,?,?,?,?,?)");
    for (const auto& p : providers.items()) {
        if (p.value().at("status") != "ok")
            continue;
        for (const auto& w : p.value().at("windows")) {
            save.bind(1, user);
            save.bind(2, p.key());
            save.bind(3, w.at("label").get_ref<const std::string&>());
            save.bind(4, p.value().at("last_success_at").get<std::int64_t>());
            save.bind(5, w.at("remaining_percent").get<int>());
            const auto reset = w.value<std::int64_t>("resets_at", 0);
            if (reset)
                save.bind(6, reset);
            else
                save.bind_null(6);
            save.row();
            save.reset();
        }
    }
    Statement last(db_, "SELECT MAX(seq) FROM journal WHERE user_id=?");
    last.bind(1, user);
    last.row();
    const auto seq = last.number(0);
    last.reset();
    tx.commit();
    return seq;
}
nlohmann::json AgentHistory::page(const std::string& user, std::int64_t after) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT seq,provider,window,sampled_at,remaining_percent,resets_at FROM journal "
                     "WHERE user_id=? AND seq>? ORDER BY seq LIMIT 256");
    q.bind(1, user);
    q.bind(2, after);
    auto rows = nlohmann::json::array();
    while (q.row())
        rows.push_back({{"seq", q.number(0)},
                        {"provider", q.text(1)},
                        {"window", q.text(2)},
                        {"sampled_at", q.number(3)},
                        {"remaining_percent", q.number(4)},
                        {"resets_at", q.number(5)}});
    return {{"source", source}, {"user_id", user}, {"rows", std::move(rows)}};
}

History::History(const std::filesystem::path& path) : Database(path) {
    exec(db_, "CREATE TABLE IF NOT EXISTS series("
              "id INTEGER PRIMARY KEY, source TEXT NOT NULL, device TEXT NOT NULL,"
              "user_id TEXT NOT NULL, username TEXT NOT NULL, provider TEXT NOT NULL, window TEXT NOT NULL,"
              "UNIQUE(source,user_id,provider,window));"
              "CREATE TABLE IF NOT EXISTS readings("
              "series_id INTEGER NOT NULL REFERENCES series(id), sampled_at INTEGER NOT NULL,"
              "remaining_percent INTEGER NOT NULL, resets_at INTEGER,"
              "PRIMARY KEY(series_id,sampled_at)) WITHOUT ROWID;"
              "CREATE TABLE IF NOT EXISTS sync(source TEXT NOT NULL,user_id TEXT NOT NULL,"
              "seq INTEGER NOT NULL,PRIMARY KEY(source,user_id)) WITHOUT ROWID;");
}
std::int64_t History::cursor(const std::string& source, const std::string& user) {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT seq FROM sync WHERE source=? AND user_id=?");
    q.bind(1, source);
    q.bind(2, user);
    return q.row() ? q.number(0) : 0;
}
void History::import(const std::string& source, const std::string& device, const std::string& user,
                     const std::string& username, std::int64_t after, const nlohmann::json& page) {
    const auto& rows = page.at("rows");
    if (page.at("source") != source || page.at("user_id") != user || !rows.is_array() || rows.size() > 256)
        throw std::runtime_error("Invalid history page");
    if (rows.empty())
        return;
    std::lock_guard lock(mutex_);
    Transaction tx(db_);
    Statement add(
        db_,
        "INSERT OR IGNORE INTO series(source,user_id,provider,window,device,username) VALUES(?,?,?,?,?,?)");
    Statement save(db_, "INSERT OR IGNORE INTO readings SELECT id,?5,?6,NULLIF(?7,0) FROM series "
                        "WHERE source=?1 AND user_id=?2 AND provider=?3 AND window=?4");
    for (const auto& row : rows) {
        for (const char* key : {"seq", "remaining_percent", "sampled_at", "resets_at"})
            if (!row.at(key).is_number_integer())
                throw std::runtime_error("Invalid history integer");
        const auto seq = row.at("seq").get<std::int64_t>();
        const auto& provider = row.at("provider").get_ref<const std::string&>();
        const auto& window = row.at("window").get_ref<const std::string&>();
        const auto percent = row.at("remaining_percent").get<std::int64_t>();
        const auto at = row.at("sampled_at").get<std::int64_t>(),
                   reset = row.at("resets_at").get<std::int64_t>();
        if (seq <= after || (provider != "codex" && provider != "claude") || window.empty() ||
            window.size() > 16384 || percent < 0 || percent > 100 || at <= 0 || reset < 0)
            throw std::runtime_error("Invalid history reading");
        for (auto* stmt : {&add, &save}) {
            stmt->bind(1, source);
            stmt->bind(2, user);
            stmt->bind(3, provider);
            stmt->bind(4, window);
        }
        add.bind(5, device);
        add.bind(6, username);
        add.row();
        add.reset();
        save.bind(5, at);
        save.bind(6, percent);
        save.bind(7, reset);
        save.row();
        save.reset();
        after = seq;
    }
    // An alias can deliver the same page after another worker already advanced.
    Statement advance(db_, "INSERT OR REPLACE INTO sync SELECT ?1,?2,MAX(?3,COALESCE("
                           "(SELECT seq FROM sync WHERE source=?1 AND user_id=?2),0))");
    advance.bind(1, source);
    advance.bind(2, user);
    advance.bind(3, after);
    advance.row();
    tx.commit();
}

nlohmann::json History::series() {
    std::lock_guard lock(mutex_);
    Statement q(db_, "SELECT id,device,username,user_id,provider,window FROM series ORDER BY "
                     "device,username,user_id,provider,window");
    auto rows = nlohmann::json::array();
    while (q.row())
        rows.push_back({{"id", q.number(0)},
                        {"device", q.text(1)},
                        {"username", q.text(2)},
                        {"user_id", q.text(3)},
                        {"provider", q.text(4)},
                        {"window", q.text(5)}});
    return rows;
}
nlohmann::json History::trend(std::int64_t id, int days, std::int64_t now) {
    const auto start = now - days * 86400 + 1;
    const int width = days * 3600; // 24 equally spaced buckets for every range.
    std::lock_guard lock(mutex_);
    Statement q(db_,
                "SELECT (sampled_at-?2)/?4, MIN(remaining_percent), MAX(remaining_percent), COUNT(*) "
                "FROM readings WHERE series_id=?1 AND sampled_at BETWEEN ?2 AND ?3 GROUP BY 1 ORDER BY 1");
    q.bind(1, id);
    q.bind(2, start);
    q.bind(3, now);
    q.bind(4, width);
    auto buckets = nlohmann::json::array();
    while (q.row())
        buckets.push_back(
            {{"index", q.number(0)}, {"min", q.number(1)}, {"max", q.number(2)}, {"count", q.number(3)}});
    return {{"start", start}, {"end", now}, {"bucket_seconds", width}, {"buckets", std::move(buckets)}};
}
} // namespace usage::fleet
