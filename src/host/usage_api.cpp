#include "host/usage_api.hpp"
#include "host/fleet.hpp"
#include "host/platform.hpp"
#include "fleet/server.hpp"
#include <future>

namespace usage::host {
using namespace std::chrono_literals;
UsageApiSession::UsageApiSession(std::string initial)
    : latest_(std::move(initial)), worker_([this] { run(); }) {}
UsageApiSession::~UsageApiSession() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    worker_.join();
}
void UsageApiSession::update(std::string snapshot) {
    {
        std::lock_guard lock(mutex_);
        if (latest_ == snapshot)
            return;
        latest_ = std::move(snapshot);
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
    while (!stopping_) {
        const auto packet = latest_;
        changed_ = false;
        lock.unlock();
        const bool sent = send_usage_message(packet, endpoint);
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
        if (!sent && !server.valid() && now >= next_attempt) {
            stop_server = false;
            server = std::async(std::launch::async,
                                [&] { fleet::serve_usage_api({}, 8787, true, stop_server, endpoint); });
            next_attempt = now + 5s;
        }
        lock.lock();
        wake_.wait_for(lock, sent ? 5s : 200ms, [&] { return stopping_ || changed_; });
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
