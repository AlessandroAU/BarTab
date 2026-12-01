#include "host/usage_api.hpp"
#include "host/fleet.hpp"
#include "host/platform.hpp"
#include "fleet/server.hpp"
#if defined(_WIN32) || defined(__linux__)
#include "fleet/history.hpp"
#endif
#include <future>

namespace usage::host {
using namespace std::chrono_literals;
UsageApiSession::UsageApiSession(std::string initial, bool share, bool record)
    : latest_(std::move(initial)), share_(share), record_(record), worker_([this] { run(); }) {}
UsageApiSession::~UsageApiSession() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    worker_.join();
}
void UsageApiSession::update(std::string snapshot, bool record) {
    {
        std::lock_guard lock(mutex_);
        if (latest_ == snapshot && record_ == record)
            return;
        latest_ = std::move(snapshot);
        record_ = record;
        changed_ = true;
    }
    wake_.notify_one();
}
void UsageApiSession::run() {
#if defined(_WIN32) || defined(__linux__)
    const auto endpoint = fleet::publisher_endpoint();
    std::atomic<bool> stop_server{};
    std::future<void> server;
    auto next_attempt = std::chrono::steady_clock::now();
    std::string last_error;
    std::unique_lock lock(mutex_);
    bool published = false;
    std::unique_ptr<fleet::AgentHistory> archive;
    std::string user, recorded;
    while (!stopping_) {
        const auto packet = latest_;
        const bool record = record_;
        changed_ = false;
        lock.unlock();
        if (record && packet != recorded) {
            try {
                auto providers = nlohmann::json::parse(packet);
                providers.erase("codex_resets");
                if (providers.at("codex").at("status") == "ok" ||
                    providers.at("claude").at("status") == "ok") {
                    if (!archive) {
                        user = fleet::current_user_id();
                        archive = std::make_unique<fleet::AgentHistory>(fleet::history_path(false));
                    }
                    archive->record(user, providers, share_);
                }
                recorded = packet;
            } catch (const std::exception& e) {
                if (last_error != e.what())
                    log("Usage history: " + std::string(e.what()));
                last_error = e.what();
            }
        }
        const bool sent = share_ && send_usage_message(packet, endpoint);
        published |= sent;
        if (server.valid() && server.wait_for(0s) == std::future_status::ready) {
            try {
                server.get();
            } catch (const std::exception& error) {
                if (last_error != error.what()) {
                    last_error = error.what();
                    log("Usage API: " + last_error);
                }
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (share_ && !sent && !server.valid() && now >= next_attempt) {
            stop_server = false;
            server = std::async(std::launch::async,
                                [&] { fleet::serve_usage_api({}, 8787, true, stop_server, endpoint); });
            next_attempt = now + 5s;
        }
        lock.lock();
        wake_.wait_for(lock, sent || !share_ ? 5s : 200ms, [&] { return stopping_ || changed_; });
    }
    lock.unlock();
    if (published) {
        // On a busy pipe a write can fail transiently. Retract this OS user's row
        // before the settings change returns, including when another session hosts it.
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (send_usage_message(fleet::withdraw_message, endpoint))
                break;
            std::this_thread::sleep_for(25ms);
        }
    }
    stop_server = true;
    if (server.valid())
        server.wait();
#endif
}
} // namespace usage::host
