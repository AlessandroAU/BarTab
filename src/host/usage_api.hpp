#pragma once
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace usage::host {
// Each enabled desktop publishes to the machine-wide endpoint. When necessary
// one of the desktops also owns that endpoint until it exits or opts out.
class UsageApiSession {
  public:
    UsageApiSession(std::string initial, bool share, bool record);
    ~UsageApiSession();
    void update(std::string snapshot, bool record);

  private:
    void run();
    std::mutex mutex_;
    std::condition_variable wake_;
    std::string latest_;
    bool share_, record_;
    bool changed_{true}, stopping_{};
    std::thread worker_;
};
} // namespace usage::host
