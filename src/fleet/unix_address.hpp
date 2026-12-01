#pragma once
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <sys/socket.h>
#include <sys/un.h>

namespace usage::fleet {
// An @ prefix denotes a Linux abstract socket. The kernel releases it on exit,
// so unprivileged desktop sessions can share a listener without a runtime directory.
struct UnixAddress {
    sockaddr_un addr{};
    socklen_t length{};
    bool abstract{};
    explicit UnixAddress(const std::filesystem::path& path) {
        const auto& name = path.native();
        if (name.empty() || name.size() >= sizeof(addr.sun_path))
            return;
        abstract = name.front() == '@';
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, name.c_str(), name.size() + 1);
        if (abstract)
            addr.sun_path[0] = 0;
        length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size() + !abstract);
    }
};
} // namespace usage::fleet
