#pragma once
#include "fleet/platform.hpp"
#include <mdns.h>
#ifndef _WIN32
#include <arpa/inet.h>
#endif
#include <cstring>
#include <stdexcept>

namespace usage::fleet::dns {
using Socket = decltype(::socket(AF_INET, SOCK_DGRAM, 0));
struct Datagram {
    Socket fd;
    explicit Datagram(Socket value) : fd(value) {}
    Datagram(const Datagram&) = delete;
    Datagram& operator=(const Datagram&) = delete;
    ~Datagram() {
#ifdef _WIN32
        closesocket(fd);
#else
        close(fd);
#endif
    }
};
template <class T> void option(Socket fd, int level, int name, const T& value) {
    if (setsockopt(fd, level, name, reinterpret_cast<const char*>(&value), sizeof(value)) != 0)
        throw std::runtime_error("Could not configure mDNS socket option " + std::to_string(name));
}
struct Address {
    sockaddr_storage storage{};
    socklen_t size{};
    sockaddr* ptr() {
        return reinterpret_cast<sockaddr*>(&storage);
    }
};
inline Address multicast(Socket fd, const Interface& iface, bool listener) {
    option(fd, SOL_SOCKET, SO_REUSEADDR, 1);
#ifdef _WIN32
    option(fd, SOL_SOCKET, SO_RCVTIMEO, DWORD{250});
#else
    option(fd, SOL_SOCKET, SO_RCVTIMEO, timeval{0, 250000});
#endif
    Address group;
    if (iface.ipv6) {
        sockaddr_in6 local{};
        local.sin6_family = AF_INET6;
        local.sin6_port = listener ? htons(MDNS_PORT) : 0;
        if (!listener) {
            inet_pton(AF_INET6, iface.address.c_str(), &local.sin6_addr);
            local.sin6_scope_id = iface.index;
        }
        if (bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0)
            throw std::runtime_error("Cannot bind IPv6 mDNS port");
        ipv6_mreq membership{};
        inet_pton(AF_INET6, "ff02::fb", &membership.ipv6mr_multiaddr);
        membership.ipv6mr_interface = iface.index;
        if (listener)
            option(fd, IPPROTO_IPV6, IPV6_JOIN_GROUP, membership);
        option(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, iface.index);
        option(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, 255);
#ifdef IPV6_MULTICAST_ALL
        option(fd, IPPROTO_IPV6, IPV6_MULTICAST_ALL, 0);
#endif
        local.sin6_port = htons(MDNS_PORT);
        local.sin6_addr = membership.ipv6mr_multiaddr;
        local.sin6_scope_id = iface.index;
        std::memcpy(&group.storage, &local, sizeof(local));
        group.size = sizeof(local);
    } else {
        ip_mreq membership{};
        inet_pton(AF_INET, "224.0.0.251", &membership.imr_multiaddr);
        inet_pton(AF_INET, iface.address.c_str(), &membership.imr_interface);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = listener ? htons(MDNS_PORT) : 0;
        if (!listener)
            local.sin_addr = membership.imr_interface;
#ifdef _WIN32
        local.sin_addr = membership.imr_interface;
#endif
        if (bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0)
            throw std::runtime_error("Cannot bind IPv4 mDNS port");
        if (listener)
            option(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, membership);
        option(fd, IPPROTO_IP, IP_MULTICAST_IF, membership.imr_interface);
        option(fd, IPPROTO_IP, IP_MULTICAST_TTL, 255);
#ifdef IP_MULTICAST_ALL
        option(fd, IPPROTO_IP, IP_MULTICAST_ALL, 0);
#endif
        local.sin_port = htons(MDNS_PORT);
        local.sin_addr = membership.imr_multiaddr;
        std::memcpy(&group.storage, &local, sizeof(local));
        group.size = sizeof(local);
    }
    return group;
}
inline constexpr mdns_string_t service{MDNS_STRING_CONST("_bartab._tcp.local.")};
} // namespace usage::fleet::dns
