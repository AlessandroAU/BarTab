#pragma once
#include "fleet/platform.hpp"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <array>
#include <cstring>
#include <exception>
#include <optional>

namespace usage::fleet {
// The Usage API and dashboard serve the local network only. A peer is local when it
// is loopback, in a private, unique-local or link-local range, or on the subnet of
// one of this machine's interfaces. Servers refuse anything else when accepting
// the connection, before any HTTP is parsed, so the listeners stay unreachable
// from the internet even on a machine with a public or global IPv6 address.
struct Peer {
    bool ipv6{};
    std::array<unsigned char, 16> bytes{};
};

// IPv4-mapped IPv6 addresses (from a dual-stack listener) become IPv4.
inline std::optional<Peer> peer_address(const sockaddr* address) {
    Peer peer;
    if (address->sa_family == AF_INET) {
        std::memcpy(peer.bytes.data(), &reinterpret_cast<const sockaddr_in*>(address)->sin_addr, 4);
        return peer;
    }
    if (address->sa_family != AF_INET6)
        return {};
    const auto* v6 = reinterpret_cast<const unsigned char*>(&reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr);
    static constexpr unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    if (std::memcmp(v6, mapped, sizeof(mapped)) == 0) {
        std::memcpy(peer.bytes.data(), v6 + 12, 4);
        return peer;
    }
    peer.ipv6 = true;
    std::memcpy(peer.bytes.data(), v6, 16);
    return peer;
}

inline bool loopback(const Peer& p) {
    if (!p.ipv6)
        return p.bytes[0] == 127;
    for (int i = 0; i < 15; ++i)
        if (p.bytes[i])
            return false;
    return p.bytes[15] == 1;
}
inline bool link_local(const Peer& p) {
    return p.ipv6 ? p.bytes[0] == 0xfe && (p.bytes[1] & 0xc0) == 0x80 : p.bytes[0] == 169 && p.bytes[1] == 254;
}
inline bool private_range(const Peer& p) {
    if (p.ipv6)
        return (p.bytes[0] & 0xfe) == 0xfc; // fc00::/7
    return p.bytes[0] == 10 || (p.bytes[0] == 172 && (p.bytes[1] & 0xf0) == 16) ||
           (p.bytes[0] == 192 && p.bytes[1] == 168);
}
inline bool on_link(const Interface& iface, const Peer& p) {
    const unsigned bits = p.ipv6 ? 128 : 32;
    unsigned char local[16]{};
    if (iface.ipv6 != p.ipv6 || !iface.prefix_length || iface.prefix_length > bits ||
        inet_pton(iface.ipv6 ? AF_INET6 : AF_INET, iface.address.c_str(), local) != 1)
        return false;
    for (unsigned bit = 0; bit < iface.prefix_length; ++bit)
        if ((local[bit / 8] ^ p.bytes[bit / 8]) & (0x80 >> (bit % 8)))
            return false;
    return true;
}

inline bool local_peer(const sockaddr* address) {
    const auto peer = peer_address(address);
    if (!peer)
        return false;
    if (loopback(*peer) || link_local(*peer) || private_range(*peer))
        return true;
    try {
        for (const auto& iface : interfaces())
            if (on_link(iface, *peer))
                return true;
    } catch (const std::exception&) {
        // Without the interface list, only the fixed local ranges qualify.
    }
    return false;
}
// For an accepted TCP connection.
template <class Socket> bool local_connection(Socket socket) {
    sockaddr_storage storage{};
    socklen_t size = sizeof(storage);
    return getpeername(socket, reinterpret_cast<sockaddr*>(&storage), &size) == 0 &&
           local_peer(reinterpret_cast<const sockaddr*>(&storage));
}
} // namespace usage::fleet
