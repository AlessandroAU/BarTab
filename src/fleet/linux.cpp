#include "fleet/cache.hpp"
#include "fleet/platform.hpp"
#include <arpa/inet.h>
#include <bitset>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <ifaddrs.h>
#include <memory>
#include <net/if.h>
#include <poll.h>
#include <pwd.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include "fleet/unix_address.hpp"
#include <unistd.h>
#include <utility>

namespace usage::fleet {
namespace {
struct Fd {
    int value;
    explicit Fd(int fd) : value(fd) {}
    Fd(Fd&& other) noexcept : value(std::exchange(other.value, -1)) {}
    ~Fd() {
        if (value >= 0)
            close(value);
    }
};
void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}
struct Client {
    Fd fd;
    Clock::time_point accepted;
    std::string packet;
};
bool receive(Cache& cache, Client& client) {
    char buffer[4096];
    const auto count = recv(client.fd.value, buffer, sizeof(buffer), 0);
    if (count <= 0)
        return count == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK);
    client.packet.append(buffer, static_cast<size_t>(count));
    const auto end = client.packet.find('\n');
    if (end == std::string::npos)
        return client.packet.size() >= max_snapshot;
    if (end >= max_snapshot)
        return true;
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (!getsockopt(client.fd.value, SOL_SOCKET, SO_PEERCRED, &peer, &size)) {
        passwd entry{}, *found{};
        std::vector<char> scratch(4096);
        while (getpwuid_r(peer.uid, &entry, scratch.data(), scratch.size(), &found) == ERANGE)
            scratch.resize(scratch.size() * 2);
        cache.publish(std::to_string(peer.uid), found ? found->pw_name : "",
                      std::string_view(client.packet).substr(0, end), client.accepted);
    }
    return true;
}
} // namespace

std::vector<Interface> interfaces(const std::string& host) {
    std::vector<Interface> matches;
    ifaddrs* first{};
    if (getifaddrs(&first) != 0)
        fail("getifaddrs");
    std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> list(first, freeifaddrs);
    for (auto* i = first; i; i = i->ifa_next) {
        if (!i->ifa_addr || !(i->ifa_flags & IFF_UP))
            continue;
        const auto family = i->ifa_addr->sa_family;
        if (family != AF_INET && family != AF_INET6)
            continue;
        const void* addr =
            family == AF_INET
                ? static_cast<const void*>(&reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr)
                : static_cast<const void*>(&reinterpret_cast<sockaddr_in6*>(i->ifa_addr)->sin6_addr);
        char text[INET6_ADDRSTRLEN]{};
        unsigned char requested[16];
        if (inet_ntop(family, addr, text, sizeof(text)) &&
            (host.empty() || host == i->ifa_name ||
             (inet_pton(family, host.c_str(), requested) == 1 &&
              std::memcmp(addr, requested, family == AF_INET ? 4 : 16) == 0))) {
            unsigned prefix = 0;
            if (i->ifa_netmask) {
                auto* mask = family == AF_INET
                                 ? reinterpret_cast<const unsigned char*>(
                                       &reinterpret_cast<sockaddr_in*>(i->ifa_netmask)->sin_addr)
                                 : reinterpret_cast<const unsigned char*>(
                                       &reinterpret_cast<sockaddr_in6*>(i->ifa_netmask)->sin6_addr);
                for (int j = 0; j < (family == AF_INET ? 4 : 16); ++j)
                    prefix += static_cast<unsigned>(std::bitset<8>(mask[j]).count());
            }
            matches.push_back({text, if_nametoindex(i->ifa_name), family == AF_INET6, prefix});
        }
    }
    return matches;
}

void serve_publishers(Cache& cache, const std::atomic<bool>& stopping, const std::filesystem::path& endpoint,
                      const std::function<void()>& ready) {
    const char* path = endpoint.c_str();
    UnixAddress address(endpoint);
    if (!address.length)
        throw std::runtime_error("Invalid Usage API socket path");
    Fd directory(-1);
    if (!address.abstract) {
        directory.value =
            open(std::filesystem::absolute(path).parent_path().c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        if (directory.value < 0 || flock(directory.value, LOCK_EX | LOCK_NB) != 0)
            fail("lock Usage API runtime directory");
        struct stat status {};
        if (lstat(path, &status) == 0) {
            if (!S_ISSOCK(status.st_mode))
                throw std::runtime_error("Usage API socket path is occupied by another file");
            if (unlink(path) != 0)
                fail("unlink stale socket");
        } else if (errno != ENOENT) {
            fail("inspect socket");
        }
    }
    Fd listener(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    if (listener.value < 0 ||
        bind(listener.value, reinterpret_cast<sockaddr*>(&address.addr), address.length) != 0)
        fail("bind publisher socket");
    struct Cleanup {
        const char* path;
        ~Cleanup() {
            if (path)
                unlink(path);
        }
    } cleanup{address.abstract ? nullptr : path};
    if ((!address.abstract && chmod(path, 0666) != 0) || listen(listener.value, 32) != 0)
        fail("listen on publisher socket");

    std::vector<std::unique_ptr<Client>> clients;
    if (ready)
        ready();
    while (!stopping) {
        std::vector<pollfd> fds{{listener.value, POLLIN, 0}};
        for (const auto& client : clients)
            fds.push_back({client->fd.value, POLLIN, 0});
        if (poll(fds.data(), fds.size(), 250) < 0) {
            if (errno == EINTR)
                continue;
            fail("poll publisher sockets");
        }
        for (size_t i = clients.size(); i > 0; --i) {
            auto& client = *clients[i - 1];
            if (Clock::now() - client.accepted >= std::chrono::seconds(2) ||
                (fds[i].revents && receive(cache, client)))
                clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
        if (fds[0].revents & POLLIN) {
            Fd fd(accept4(listener.value, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC));
            if (fd.value >= 0 && clients.size() < 32)
                clients.push_back(std::make_unique<Client>(Client{std::move(fd), Clock::now(), {}}));
        }
    }
}
} // namespace usage::fleet
