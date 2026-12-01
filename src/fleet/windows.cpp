#include "fleet/cache.hpp"
#include "fleet/platform.hpp"
#include "windows/platform.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <sddl.h>
#include <array>
#include <memory>
#include <system_error>

namespace usage::fleet {
namespace {
[[noreturn]] void fail(const char* operation, DWORD error = GetLastError()) {
    throw std::system_error(static_cast<int>(error), std::system_category(), operation);
}
struct Handle {
    HANDLE value{};
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

void publish(Cache& cache, HANDLE pipe, std::string_view packet, Clock::time_point accepted) {
    // ReadFile has completed. The pipe token identifies the writer of those bytes.
    Handle token;
    if (!ImpersonateNamedPipeClient(pipe))
        return;
    const bool opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token.value) != FALSE;
    if (!RevertToSelf())
        std::terminate();
    if (!opened)
        return;
    DWORD size{};
    GetTokenInformation(token.value, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    if (!GetTokenInformation(token.value, TokenUser, buffer.data(), size, &size))
        return;
    PSID sid = reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;
    wchar_t* raw{};
    if (!ConvertSidToStringSidW(sid, &raw))
        return;
    std::unique_ptr<void, decltype(&LocalFree)> storage(raw, LocalFree);
    std::string name;
    DWORD chars{}, domain_chars{};
    SID_NAME_USE use{};
    LookupAccountSidW(nullptr, sid, nullptr, &chars, nullptr, &domain_chars, &use);
    std::vector<wchar_t> account(chars), domain(domain_chars);
    if (chars &&
        LookupAccountSidW(nullptr, sid, account.data(), &chars, domain.data(), &domain_chars, &use)) {
        if (domain_chars)
            name = windows::utf8(domain.data()) + "\\";
        name += windows::utf8(account.data());
    }
    cache.publish(windows::utf8(raw), name, packet, accepted);
}

class Pipe {
  public:
    Pipe(const std::filesystem::path& endpoint, SECURITY_ATTRIBUTES& security, bool first) {
        event_.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event_.value)
            fail("create publisher event");
        handle_.value = CreateNamedPipeW(
            endpoint.c_str(),
            PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
            PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 0,
            static_cast<DWORD>(max_snapshot), 0, &security);
        if (handle_.value == INVALID_HANDLE_VALUE)
            fail("create publisher pipe");
        connect(true);
    }
    ~Pipe() {
        cancel();
    }
    HANDLE event() const {
        return event_.value;
    }
    void expire() {
        if (reading_ && Clock::now() - accepted_ >= std::chrono::seconds(2)) {
            cancel();
            connect();
        }
    }
    void complete(Cache& cache) {
        DWORD count{};
        if (pending_) {
            pending_ = false;
            if (!GetOverlappedResult(handle_.value, &io_, &count, FALSE)) {
                connect();
                return;
            }
        }
        if (reading_) {
            used_ += count;
            std::string_view bytes(buffer_.data(), used_);
            const auto end = bytes.find('\n');
            if (end != bytes.npos)
                publish(cache, handle_.value, bytes.substr(0, end), accepted_);
            if (end != bytes.npos || !count || used_ == buffer_.size()) {
                connect();
                return;
            }
        } else {
            accepted_ = Clock::now();
            reading_ = true;
        }
        reset_event();
        if (ReadFile(handle_.value, buffer_.data() + used_, static_cast<DWORD>(buffer_.size() - used_),
                     nullptr, &io_) ||
            GetLastError() == ERROR_IO_PENDING)
            pending_ = true;
        else
            connect();
    }

  private:
    Handle event_, handle_;
    OVERLAPPED io_{};
    bool reading_{}, pending_{};
    Clock::time_point accepted_;
    std::array<char, max_snapshot> buffer_;
    std::size_t used_{};
    void reset_event() {
        ResetEvent(event_.value);
        io_ = {};
        io_.hEvent = event_.value;
    }
    void cancel() {
        if (!pending_)
            return;
        CancelIoEx(handle_.value, &io_);
        DWORD ignored{};
        GetOverlappedResult(handle_.value, &io_, &ignored, TRUE);
        pending_ = false;
    }
    void connect(bool first = false) {
        if (!first)
            DisconnectNamedPipe(handle_.value);
        used_ = 0;
        reading_ = false;
        reset_event();
        for (;;) {
            if (ConnectNamedPipe(handle_.value, &io_) || GetLastError() == ERROR_IO_PENDING) {
                pending_ = true;
                return;
            }
            const auto error = GetLastError();
            if (error == ERROR_PIPE_CONNECTED) {
                SetEvent(event_.value);
                return;
            }
            // A short-lived publisher can disappear between disconnect and accept.
            if (error != ERROR_NO_DATA)
                fail("accept publisher", error);
            DisconnectNamedPipe(handle_.value);
            reset_event();
        }
    }
};
} // namespace

std::vector<Interface> interfaces(const std::string& host) {
    std::vector<Interface> matches;
    ULONG size = 16 * 1024;
    ULONG result;
    std::vector<BYTE> buffer;
    IP_ADAPTER_ADDRESSES* adapters;
    do {
        buffer.resize(size);
        adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        result = GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, adapters, &size);
    } while (result == ERROR_BUFFER_OVERFLOW);
    if (result != NO_ERROR)
        fail("enumerate LAN interfaces", result);
    for (auto* a = adapters; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp)
            continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            const auto* socket = u->Address.lpSockaddr;
            const auto family = socket->sa_family;
            if (family != AF_INET && family != AF_INET6)
                continue;
            const void* addr =
                family == AF_INET
                    ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in*>(socket)->sin_addr)
                    : static_cast<const void*>(&reinterpret_cast<const sockaddr_in6*>(socket)->sin6_addr);
            unsigned char requested[16];
            char text[INET6_ADDRSTRLEN]{};
            if (inet_ntop(family, addr, text, sizeof(text)) &&
                (host.empty() || host == windows::utf8(a->FriendlyName) || host == a->AdapterName ||
                 (inet_pton(family, host.c_str(), requested) == 1 &&
                  std::memcmp(requested, addr, family == AF_INET ? 4 : 16) == 0)))
                matches.push_back({text, family == AF_INET ? a->IfIndex : a->Ipv6IfIndex, family == AF_INET6,
                                   u->OnLinkPrefixLength});
        }
    }
    return matches;
}

void serve_publishers(Cache& cache, const std::atomic<bool>& stopping, const std::filesystem::path& endpoint,
                      const std::function<void()>& ready) {
    PSECURITY_DESCRIPTOR descriptor{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(D;;GA;;;NU)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)(A;;0x100102;;;AU)", SDDL_REVISION_1,
            &descriptor, nullptr))
        fail("publisher pipe permissions");
    std::unique_ptr<void, decltype(&LocalFree)> storage(descriptor, LocalFree);
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    std::array<std::unique_ptr<Pipe>, 8> pipes;
    std::array<HANDLE, 8> events;
    for (std::size_t i = 0; i != pipes.size(); ++i) {
        pipes[i] = std::make_unique<Pipe>(endpoint, security, i == 0);
        events[i] = pipes[i]->event();
    }
    if (ready)
        ready();
    while (!stopping) {
        auto result = WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, 250);
        if (result == WAIT_FAILED)
            fail("wait for publishers");
        if (result < events.size())
            pipes[result]->complete(cache);
        for (auto& pipe : pipes)
            pipe->expire();
    }
}
} // namespace usage::fleet
