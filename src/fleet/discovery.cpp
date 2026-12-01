#include "fleet/platform.hpp"
#include "fleet/mdns_socket.hpp"
#include "fleet/peer.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstring>
#include <stdexcept>

namespace usage::fleet {
namespace {
using namespace dns;
using namespace std::chrono_literals;
mdns_string_t view(const std::string& s) {
    return {s.data(), s.size()};
}
constexpr mdns_string_t enumeration{MDNS_STRING_CONST("_services._dns-sd._udp.local.")};
struct Records {
    std::string instance, host;
    // Enumeration PTR, service PTR, instance SRV/TXT, target A or AAAA.
    std::array<mdns_record_t, 5> values{};
    Records(const Interface& iface, const std::string& label, std::uint16_t port)
        : instance(label + "." + service.str), host(label + ".local.") {
        auto& [browse, ptr, srv, txt, addr] = values;
        browse.name = enumeration;
        browse.type = MDNS_RECORDTYPE_PTR;
        browse.data.ptr.name = service;
        ptr.name = service;
        ptr.type = MDNS_RECORDTYPE_PTR;
        ptr.data.ptr.name = view(instance);
        srv.name = txt.name = view(instance);
        srv.type = MDNS_RECORDTYPE_SRV;
        srv.data.srv.name = view(host);
        srv.data.srv.port = port;
        txt.type = MDNS_RECORDTYPE_TXT;
        txt.data.txt = {{MDNS_STRING_CONST("api")}, {MDNS_STRING_CONST("1")}};
        addr.name = view(host);
        addr.type = iface.ipv6 ? MDNS_RECORDTYPE_AAAA : MDNS_RECORDTYPE_A;
        if (iface.ipv6)
            inet_pton(AF_INET6, iface.address.c_str(), &addr.data.aaaa.addr.sin6_addr);
        else
            inet_pton(AF_INET, iface.address.c_str(), &addr.data.a.addr.sin_addr);
    }
};
bool equal(mdns_string_t a, mdns_string_t b) {
    return a.length == b.length &&
           std::equal(a.str, a.str + a.length, b.str,
                      [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

void response(Socket fd, Address& target, const Records& records, size_t answer, unsigned ttl,
              bool legacy = false, uint16_t id = 0, mdns_record_type_t question = MDNS_RECORDTYPE_ANY) {
    alignas(4) std::array<char, 2048> packet{};
    auto* header = reinterpret_cast<mdns_header_t*>(packet.data());
    header->flags = htons(0x8400);
    header->query_id = htons(id);
    header->answer_rrs = htons(1);
    mdns_string_table_t table{};
    void* pos = packet.data() + sizeof(*header);
    const auto& rr = records.values[answer];
    if (legacy) {
        header->questions = htons(1);
        pos = mdns_answer_add_question_unicast(packet.data(), packet.size(), pos, question, rr.name.str,
                                               rr.name.length, &table);
    }
    auto append = [&](mdns_record_t r) {
        if (!pos)
            return;
        r.ttl = ttl;
        r.rclass = MDNS_CLASS_IN;
        if (!legacy && r.type != MDNS_RECORDTYPE_PTR)
            r.rclass |= MDNS_CACHE_FLUSH;
        if (r.type == MDNS_RECORDTYPE_TXT)
            pos = mdns_answer_add_txt_record(packet.data(), packet.size(), pos, &r, 1, r.rclass, ttl, &table);
        else
            pos = mdns_answer_add_record(packet.data(), packet.size(), pos, r, &table);
    };
    append(rr);
    if (answer >= 1 && answer <= 3) {
        uint16_t count{};
        for (size_t i = 2; i <= 4; ++i) {
            if (i == answer)
                continue;
            append(records.values[i]);
            ++count;
        }
        header->additional_rrs = htons(count);
    }
    if (pos)
        sendto(fd, packet.data(), static_cast<int>(static_cast<char*>(pos) - packet.data()), 0, target.ptr(),
               target.size);
}

// RFC 6762 section 11: answer only queries that come from the local link. Without
// this, a unicast query from anywhere that reaches UDP 5353 draws a reply to its
// (possibly spoofed) source.
bool from_link(const Interface& iface, Address& from) {
    const auto peer = peer_address(from.ptr());
    return peer && (loopback(*peer) || link_local(*peer) || on_link(iface, *peer));
}

void answer_questions(Socket fd, Address& from, Address& group, const Records& records, const char* packet,
                      size_t size) {
    if (size < sizeof(mdns_header_t) || (mdns_ntohs(packet + 2) & 0xf800))
        return;
    const auto questions = mdns_ntohs(packet + 4);
    size_t offset = sizeof(mdns_header_t);
    for (unsigned i = 0; i < questions; ++i) {
        char label[256];
        auto name = mdns_string_extract(packet, size, &offset, label, sizeof(label));
        if (!name.length || offset + 4 > size)
            return;
        auto type = static_cast<mdns_record_type_t>(mdns_ntohs(packet + offset));
        auto flags = mdns_ntohs(packet + offset + 2);
        offset += 4;
        const auto klass = flags & 0x7fff;
        if (klass != MDNS_CLASS_IN && klass != MDNS_CLASS_ANY)
            continue;
        for (size_t j = 0; j < records.values.size(); ++j) {
            auto& r = records.values[j];
            if ((type != MDNS_RECORDTYPE_ANY && type != r.type) || !equal(r.name, name))
                continue;
            const auto source_port = from.storage.ss_family == AF_INET
                                         ? reinterpret_cast<sockaddr_in*>(from.ptr())->sin_port
                                         : reinterpret_cast<sockaddr_in6*>(from.ptr())->sin6_port;
            const bool legacy = ntohs(source_port) != MDNS_PORT;
            response(fd, legacy || (flags & MDNS_UNICAST_RESPONSE) ? from : group, records, j,
                     legacy ? 10 : 120, legacy, legacy ? mdns_ntohs(packet) : 0, type);
            break;
        }
    }
}
} // namespace

void advertise(const Interface& iface, const std::string& hostname, std::uint16_t port,
               const std::atomic<bool>& stopping) {
    Datagram socket{::socket(iface.ipv6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP)};
    auto group = multicast(socket.fd, iface, true);
    Records records(iface, hostname.substr(0, hostname.find('.')), port);
    response(socket.fd, group, records, 1, 120);
    auto next = std::chrono::steady_clock::now() + 1s;
    alignas(4) std::array<char, 9000> packet;
    while (!stopping) {
        Address from;
        from.size = sizeof(from.storage);
        const auto n =
            recvfrom(socket.fd, packet.data(), static_cast<int>(packet.size()), 0, from.ptr(), &from.size);
        if (n > 0 && from_link(iface, from))
            answer_questions(socket.fd, from, group, records, packet.data(), static_cast<size_t>(n));
        if (std::chrono::steady_clock::now() >= next) {
            response(socket.fd, group, records, 1, 120);
            next = std::chrono::steady_clock::now() + 60s;
        }
    }
    response(socket.fd, group, records, 1, 0);
}
} // namespace usage::fleet
