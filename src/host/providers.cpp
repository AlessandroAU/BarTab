#include "host/providers.hpp"
#include "host/process_transport.hpp"
#include "host/platform.hpp"
#include "host/fleet.hpp"
#if defined(_WIN32) || defined(__linux__)
#include "fleet/history.hpp"
#endif
#include <exception>

namespace usage::host {
namespace {
AccountUsage read_limits(const std::atomic<bool>& stop, const std::filesystem::path& exe, Service service) {
    ProviderProtocol protocol(service);
    ProcessTransport process(exe, protocol.arguments(), stop);
    process.send(protocol.initialize());
    for (;;) {
        auto reply = protocol.receive(process.read_line());
        for (const auto& message : reply.messages)
            process.send(message);
        if (reply.usage)
            return std::move(*reply.usage);
    }
}
} // namespace
void ProviderSession::update_usage_api() {
    if (usage_api_)
        usage_api_->update(
            usage_snapshot(usage_, codex_interval_, claude_interval_, power_ == PowerMode::Away, record_),
            record_);
}
void UsageReader::set_interval(int seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    seconds = preference_limits::provider_interval.clamp(seconds);
    if (interval_seconds_ == seconds)
        return;
    interval_seconds_ = seconds;
    schedule_changed_ = true;
    wake_.notify_all();
}
void UsageReader::set_power(PowerMode mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (power_ == mode)
        return;
    power_ = mode;
    schedule_changed_ = true;
    wake_.notify_all();
}
UsageReader::UsageReader(Service service, AccountUsage initial, std::shared_ptr<const MockProviders> mock)
    : service_(service), mock_(std::move(mock)), latest_(std::move(initial)), worker_([this] { run(); }) {}
UsageReader::~UsageReader() {
    {
        // Under the lock, or the worker could check stop_ just before it is set
        // and then sleep through the notification; paused, it would never wake.
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable())
        worker_.join();
}
void UsageReader::refresh() {
    std::lock_guard<std::mutex> lock(mutex_);
    requested_ = true;
    wake_.notify_all();
}
bool UsageReader::take(AccountUsage& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!changed_)
        return false;
    result = latest_;
    changed_ = false;
    return true;
}
AccountUsage UsageReader::read_installed() {
    const auto detection = find_service(service_);
    const auto& exe = detection.path;
    AccountUsage result;
    result.installed = !exe.empty();
    result.error = detection.error;
    if (result.installed) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            latest_.installed = true;
            const auto path = exe.u8string();
            latest_.executable_path.assign(path.begin(), path.end());
            changed_ = true;
        }
        result = read_limits(stop_, exe, service_);
    }
    const auto path = exe.u8string();
    result.executable_path.assign(path.begin(), path.end());
    return result;
}
AccountUsage UsageReader::read_mocked() {
    const auto provider = mock_->provider(service_);
    if (provider.state != MockState::Missing) {
        // As with a real CLI: found first, so a failed read still counts as installed.
        std::lock_guard<std::mutex> lock(mutex_);
        latest_.installed = true;
        latest_.executable_path = mock_path(service_);
    }
    auto result = read_mock(service_, provider, std::time(nullptr));
    if (result.installed)
        result.executable_path = mock_path(service_);
    return result;
}
void UsageReader::run() {
    background_thread();
    while (!stop_) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            requested_ = false;
        }
        try {
            auto result = mock_ ? read_mocked() : read_installed();
            std::lock_guard<std::mutex> lock(mutex_);
            if (supersedes(latest_, result)) {
                latest_ = std::move(result);
            } else {
                // An older cached answer: keep the newer reading, which shows
                // its own age, and log each cached snapshot once.
                if (result.updated != ignored_)
                    log(std::string(service_ == Service::Claude ? "Claude" : "Codex") +
                        " answered with a reading fetched " + std::to_string(latest_.updated - result.updated) +
                        " s before the one shown, from its cache; keeping the newer one.");
                ignored_ = result.updated;
                latest_.error.clear();
            }
            changed_ = true;
        } catch (const std::exception& error) {
            std::lock_guard<std::mutex> lock(mutex_);
            // Keep the last valid reading, but never pass it off as fresh data.
            latest_.error = error.what();
            changed_ = true;
        }
        std::unique_lock<std::mutex> lock(mutex_);
        // The next reading is due one interval after this one; a change of
        // interval moves that without restarting the wait.
        const auto read_at = std::chrono::steady_clock::now();
        while (!stop_ && !requested_) {
            const auto due = read_at + std::chrono::seconds(interval_seconds_);
            if (power_ != PowerMode::Away && std::chrono::steady_clock::now() >= due)
                break;
            schedule_changed_ = false;
            const auto woken = [this] { return stop_ || requested_ || schedule_changed_; };
            if (power_ == PowerMode::Away)
                wake_.wait(lock, woken);
            else
                wake_.wait_until(lock, due, woken);
        }
    }
}
void ProviderSession::detect() {
    if (demo_)
        return;
    if (mock_) {
        for (const auto service : {Service::Codex, Service::Claude}) {
            auto& account = service == Service::Claude ? usage_.claude : usage_.codex;
            account.installed = mock_->provider(service).state != MockState::Missing;
            account.executable_path = account.installed ? mock_path(service) : std::string{};
            if (!account.installed)
                account.error.clear();
        }
        return;
    }
    detect_service(Service::Codex, usage_.codex);
    detect_service(Service::Claude, usage_.claude);
}
void ProviderSession::apply(const Preferences& preferences) {
    if (demo_)
        return;
    codex_interval_ = preferences.codex_interval;
    claude_interval_ = preferences.claude_interval;
    if (allow_usage_api_) {
        if (share_ != preferences.usage_api || (!preferences.usage_api && !preferences.record_history))
            usage_api_.reset();
        share_ = preferences.usage_api;
        record_ = preferences.record_history;
        if (!share_ && !usage_api_initialized_)
            send_usage_message(fleet::withdraw_message);
        if (!usage_api_ && (share_ || record_))
            usage_api_ = std::make_unique<UsageApiSession>(
                usage_snapshot(usage_, codex_interval_, claude_interval_, power_ == PowerMode::Away, record_),
                share_, record_);
        else
            update_usage_api();
    }
    usage_api_initialized_ = true;
    if (usage_.codex_enabled) {
        if (!codex_)
            codex_ = std::make_unique<UsageReader>(Service::Codex, usage_.codex, mock_);
        codex_->set_interval(preferences.codex_interval);
        codex_->set_power(power_);
    } else
        codex_.reset();
    if (usage_.claude_enabled) {
        if (!claude_)
            claude_ = std::make_unique<UsageReader>(Service::Claude, usage_.claude, mock_);
        claude_->set_interval(preferences.claude_interval);
        claude_->set_power(power_);
    } else
        claude_.reset();
}
void ProviderSession::refresh() {
    if (codex_)
        codex_->refresh();
    if (claude_)
        claude_->refresh();
}
void ProviderSession::set_power(PowerMode mode) {
    power_ = mode;
    update_usage_api();
    if (codex_)
        codex_->set_power(mode);
    if (claude_)
        claude_->set_power(mode);
}
ProviderSession::Update ProviderSession::poll(std::int64_t now) {
    const auto codex_before = usage_.codex;
    const auto claude_before = usage_.claude;
    const bool codex_changed = codex_ && codex_->take(usage_.codex);
    const bool claude_changed = claude_ && claude_->take(usage_.claude);
    Update result;
    result.changed = codex_changed || claude_changed;
    if (result.changed)
        update_usage_api();
    result.reset = (codex_changed && !reset_windows(codex_before, usage_.codex, now).empty()) ||
                   (claude_changed && !reset_windows(claude_before, usage_.claude, now).empty());
    return result;
}
std::optional<LocalHistory> ProviderSession::poll_history(int month) {
    using namespace std::chrono_literals;
    if (history_read_.valid()) {
        if (history_read_.wait_for(0s) != std::future_status::ready)
            return {};
        auto report = history_read_.get();
        if (report.month == month)
            return report;
    }
    const auto now = std::chrono::steady_clock::now();
    if (history_month_ == month && now < next_history_read_)
        return {};
    history_month_ = month;
    next_history_read_ = now + 5s;
    LocalHistory report;
    report.month = month;
#if defined(_WIN32) || defined(__linux__)
    if (allow_usage_api_) {
        history_read_ = std::async(std::launch::async, [month] {
            try {
                return fleet::read_local_history(fleet::history_path(false), fleet::current_user_id(), month,
                                                 std::time(nullptr));
            } catch (const std::exception& e) {
                LocalHistory failure;
                failure.month = month;
                failure.error = e.what();
                return failure;
            }
        });
        return {};
    }
#endif
    report.error = "History is available in the live widget.";
    return report;
}
} // namespace usage::host
