#include "dashboard/browse.hpp"
#include "fleet/mdns_socket.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <string_view>
#ifndef _WIN32
#include <poll.h>
#endif

namespace usage::dashboard {
namespace {
using namespace fleet::dns;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr std::uint16_t query_id = 0x4254;

std::string dns_name(const char* data, std::size_t size, std::size_t& offset) {
    char label[256];
    auto name = mdns_string_extract(data, size, &offset, label, sizeof(label));
    std::string result(name.str, name.length);
    for (char& c : result)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + ('a' - 'A'));
    return result;
}

bool api_v1(std::string_view txt) {
    while (!txt.empty()) {
        const auto n = static_cast<unsigned char>(txt.front());
        txt.remove_prefix(1);
        if (n > txt.size())
            return false;
        if (txt.substr(0, n) == "api=1")
            return true;
        txt.remove_prefix(n);
    }
    return false;
}

// The Usage API PTR reply includes its SRV, TXT and address records.
// On a multi-address interface the unicast response can originate from the primary
// address while the HTTP listener uses a secondary address on the same link.
bool on_link(const fleet::Interface& iface, const unsigned char* address, unsigned bytes) {
    unsigned char local[16]{};
    if (!iface.prefix_length || iface.prefix_length > 8 * bytes ||
        inet_pton(iface.ipv6 ? AF_INET6 : AF_INET, iface.address.c_str(), local) != 1)
        return false;
    for (unsigned bit = 0; bit < iface.prefix_length; ++bit)
        if ((local[bit / 8] ^ address[bit / 8]) & (0x80 >> (bit % 8)))
            return false;
    return true;
}
std::optional<Endpoint> decode(const char* data, std::size_t size, const Address& from,
                               const fleet::Interface& iface) {
    if (size < sizeof(mdns_header_t) || mdns_ntohs(data) != query_id ||
        (mdns_ntohs(data + 2) & 0xfa0f) != 0x8000)
        return {};
    const bool v6 = from.storage.ss_family == AF_INET6;
    const auto& a4 = reinterpret_cast<const sockaddr_in&>(from.storage);
    const auto& a6 = reinterpret_cast<const sockaddr_in6&>(from.storage);
    if ((v6 ? a6.sin6_port : a4.sin_port) != htons(MDNS_PORT))
        return {};
    const void* source =
        v6 ? static_cast<const void*>(&a6.sin6_addr) : static_cast<const void*>(&a4.sin_addr);
    std::size_t offset = sizeof(mdns_header_t);
    for (int i = 0; i < mdns_ntohs(data + 4); ++i) {
        if (!mdns_string_skip(data, size, &offset) || offset + 4 > size)
            return {};
        offset += 4;
    }
    const int records = mdns_ntohs(data + 6) + mdns_ntohs(data + 8) + mdns_ntohs(data + 10);
    std::string instance, srv_owner, target, txt_owner, address_owner;
    alignas(16) std::array<unsigned char, 16> advertised{};
    std::uint16_t port{};
    for (int i = 0; i < records; ++i) {
        auto owner = dns_name(data, size, offset);
        if (owner.empty() || offset + 10 > size)
            return {};
        auto type = mdns_ntohs(data + offset);
        auto klass = mdns_ntohs(data + offset + 2) & 0x7fff;
        auto ttl = mdns_ntohl(data + offset + 4);
        auto length = mdns_ntohs(data + offset + 8);
        offset += 10;
        auto cursor = offset;
        if (length > size - offset)
            return {};
        offset += length;
        if (klass != MDNS_CLASS_IN || !ttl)
            continue;
        if (type == MDNS_RECORDTYPE_PTR && owner == service.str) {
            instance = dns_name(data, size, cursor);
            if (cursor != offset)
                return {};
        } else if (type == MDNS_RECORDTYPE_SRV && length >= 7) {
            srv_owner = owner;
            port = mdns_ntohs(data + cursor + 4);
            cursor += 6;
            target = dns_name(data, size, cursor);
            if (cursor != offset)
                return {};
        } else if (type == MDNS_RECORDTYPE_TXT && api_v1({data + cursor, length})) {
            txt_owner = owner;
        } else if (((!v6 && type == MDNS_RECORDTYPE_A && length == 4) ||
                    (v6 && type == MDNS_RECORDTYPE_AAAA && length == 16)) &&
                   (std::memcmp(source, data + cursor, length) == 0 ||
                    on_link(iface, reinterpret_cast<const unsigned char*>(data + cursor), length))) {
            address_owner = owner;
            std::memcpy(advertised.data(), data + cursor, length);
        }
    }
    if (instance.empty() || instance != srv_owner || instance != txt_owner || target.empty() ||
        target != address_owner || !port)
        return {};
    char text[INET6_ADDRSTRLEN]{};
    if ((!v6 && (advertised[0] == 0 || advertised[0] >= 224)) ||
        (v6 && (advertised[0] == 0xff ||
                std::all_of(advertised.begin(), advertised.end(), [](auto b) { return b == 0; }))) ||
        !inet_ntop(v6 ? AF_INET6 : AF_INET, advertised.data(), text, sizeof(text)))
        return {};
    std::string host(text);
    if (v6 && advertised[0] == 0xfe && (advertised[1] & 0xc0) == 0x80)
        host += "%" + std::to_string(iface.index);
    return Endpoint{instance, host, port};
}

struct Query {
    Datagram socket;
    fleet::Interface interface;
    explicit Query(const fleet::Interface& iface)
        : socket(::socket(iface.ipv6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP)), interface(iface) {
        auto group = multicast(socket.fd, iface, false);
        // An ephemeral source port requests a direct reply and coexists with the OS mDNS daemon.
        alignas(4) std::array<char, 128> packet{};
        mdns_htons(packet.data(), query_id);
        mdns_htons(packet.data() + 4, 1);
        mdns_string_table_t table{};
        void* end =
            mdns_answer_add_question_unicast(packet.data(), packet.size(), packet.data() + 12,
                                             MDNS_RECORDTYPE_PTR, service.str, service.length, &table);
        if (!end ||
            sendto(socket.fd, packet.data(), static_cast<int>(static_cast<char*>(end) - packet.data()), 0,
                   group.ptr(), group.size) < 0)
            throw std::runtime_error("Cannot send BarTab discovery query");
    }
};
} // namespace

std::size_t browse(const std::string& interface, const std::atomic<bool>& stopping,
                   const std::function<void(Endpoint)>& found) {
    std::vector<std::unique_ptr<Query>> queries;
    std::vector<pollfd> sockets;
    for (const auto& iface : fleet::interfaces(interface)) {
        try {
            auto q = std::make_unique<Query>(iface);
            sockets.push_back({q->socket.fd, POLLIN, 0});
            queries.push_back(std::move(q));
        } catch (const std::runtime_error&) {
            // Disconnected adapters and interfaces without multicast can coexist with a working LAN.
        }
    }
    const auto until = Clock::now() + 1500ms;
    alignas(4) std::array<char, 9000> buffer;
    while (!sockets.empty() && !stopping && Clock::now() < until) {
#ifdef _WIN32
        int ready = WSAPoll(sockets.data(), static_cast<ULONG>(sockets.size()), 150);
#else
        int ready = poll(sockets.data(), sockets.size(), 150);
#endif
        if (ready <= 0)
            continue;
        for (std::size_t i = 0; i < sockets.size(); ++i) {
            if (!(sockets[i].revents & POLLIN))
                continue;
            Address from;
            from.size = sizeof(from.storage);
            auto n = recvfrom(sockets[i].fd, buffer.data(), static_cast<int>(buffer.size()), 0, from.ptr(),
                              &from.size);
            if (n > 0) {
                auto agent = decode(buffer.data(), static_cast<std::size_t>(n), from, queries[i]->interface);
                if (agent)
                    found(std::move(*agent));
            }
        }
    }
    return queries.size();
}
} // namespace usage::dashboard
