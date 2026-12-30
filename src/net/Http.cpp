// WSmacOS © 2026 Marek Wesołowski - wesmar
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include "net/Http.h"
#include "support/Handle.h"
#include "support/Sha256.h"
#include "support/Text.h"
#include <Windows.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <span>
#include <thread>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "iphlpapi.lib")

namespace WM::Net {
namespace fs = std::filesystem;
namespace {

struct InternetCloser {
    void operator()(HINTERNET h) const noexcept { if (h) WinHttpCloseHandle(h); }
};
using Internet = std::unique_ptr<std::remove_pointer_t<HINTERNET>, InternetCloser>;

bool SameAddress(const SOCKADDR_INET& a, const SOCKADDR_INET& b) {
    if (a.si_family != b.si_family) return false;
    if (a.si_family == AF_INET) return a.Ipv4.sin_addr.s_addr == b.Ipv4.sin_addr.s_addr;
    return a.si_family == AF_INET6 && std::memcmp(&a.Ipv6.sin6_addr, &b.Ipv6.sin6_addr, sizeof(IN6_ADDR)) == 0;
}

// Ends a blocked WinHTTP call at once when waiting on is pointless: the user cancels, or the address
// the connection goes out from leaves this PC (Wi-Fi switched to a mobile network, a cable pulled).
// WinHTTP notices neither until its receive timeout. Another thread ends a blocked synchronous call
// by closing its request handle (WinHttpCloseHandle); the owner then gives the handle up instead of
// closing it again (Disarm). Windows reports the network through notifications: nothing polls.
class Watch {
public:
    // `network`: also watch the network (downloads; a short request needs only Cancel).
    Watch(std::stop_token stop, bool network) : m_stop(stop) {
        if (network) {
            NL_NETWORK_CONNECTIVITY_HINT hint{};
            if (GetNetworkConnectivityHint(&hint) == NO_ERROR) m_level = hint.ConnectivityLevel;
            if (NotifyNetworkConnectivityHintChange(&Watch::OnHint, this, FALSE, &m_hintNotify) != NO_ERROR) m_hintNotify = nullptr;
            if (NotifyUnicastIpAddressChange(AF_UNSPEC, &Watch::OnAddress, this, FALSE, &m_addressNotify) != NO_ERROR) m_addressNotify = nullptr;
        }
        m_onStop.emplace(m_stop, [this] {
            std::lock_guard lock(m_mutex);
            CloseLocked();
        });
    }
    ~Watch() {
        // Both wait for a notification that is running (CancelMibChangeNotify2, ~stop_callback).
        if (m_addressNotify) CancelMibChangeNotify2(m_addressNotify);
        if (m_hintNotify) CancelMibChangeNotify2(m_hintNotify);
        m_onStop.reset();
    }
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

    // The request of the running attempt, closed at once if Cancel came first.
    void Arm(HINTERNET request) {
        std::lock_guard lock(m_mutex);
        m_request = request;
        m_closed = m_lost = false;
        m_local = {};
        if (m_stop.stop_requested()) CloseLocked();
    }

    // The request is sent: the local address of its connection is known now.
    void Connected() {
        std::lock_guard lock(m_mutex);
        if (!m_request || m_closed) return;
        WINHTTP_CONNECTION_INFO info{};
        info.cbSize = sizeof info;
        DWORD size = sizeof info;
        if (!WinHttpQueryOption(m_request, WINHTTP_OPTION_CONNECTION_INFO, &info, &size)) return;
        if (info.LocalAddress.ss_family == AF_INET) {
            std::memcpy(&m_local.Ipv4, &info.LocalAddress, sizeof m_local.Ipv4);
        } else if (info.LocalAddress.ss_family == AF_INET6) {
            sockaddr_in6 v6{};
            std::memcpy(&v6, &info.LocalAddress, sizeof v6);
            const unsigned char* b = v6.sin6_addr.u.Byte;
            const bool mapped = std::all_of(b, b + 10, [](unsigned char x) { return x == 0; }) && b[10] == 0xff && b[11] == 0xff;
            if (mapped) {  // IPv4 through a dual-stack socket: Windows reports it as IPv4
                m_local.si_family = AF_INET;
                std::memcpy(&m_local.Ipv4.sin_addr, b + 12, 4);
            } else {
                m_local.Ipv6 = v6;
            }
        }
    }

    // The owner closes the request: true = it is closed already (the handle is only given up).
    bool Disarm() {
        std::lock_guard lock(m_mutex);
        const bool closed = m_closed;
        m_request = nullptr;
        m_closed = false;
        return closed;
    }

    // Network changes so far (addresses added or removed, connectivity).
    std::uint64_t Changes() {
        std::lock_guard lock(m_mutex);
        return m_changes;
    }

    // The last request was closed because its address left this PC.
    bool Lost() {
        std::lock_guard lock(m_mutex);
        return m_lost;
    }

    // Windows reports no network at all.
    bool Offline() {
        std::lock_guard lock(m_mutex);
        return m_level == NetworkConnectivityLevelHintNone;
    }

    // Between attempts: up to `pause`, ended early by a network change; while Windows reports no
    // network at all, until there is one. Cancel ends both.
    void Pause(std::chrono::milliseconds pause) {
        std::unique_lock lock(m_mutex);
        const std::uint64_t seen = m_changes;
        m_changed.wait_for(lock, m_stop, pause, [&] { return m_changes != seen; });
        m_changed.wait(lock, m_stop, [&] { return m_level != NetworkConnectivityLevelHintNone; });
    }

private:
    void CloseLocked() {
        if (m_request && !m_closed) {
            m_closed = true;
            WinHttpCloseHandle(m_request);
        }
    }

    static void NETIOAPI_API_ OnHint(void* context, NL_NETWORK_CONNECTIVITY_HINT hint) {
        auto& self = *static_cast<Watch*>(context);
        {
            std::lock_guard lock(self.m_mutex);
            self.m_level = hint.ConnectivityLevel;
            ++self.m_changes;
        }
        self.m_changed.notify_all();
    }

    static void NETIOAPI_API_ OnAddress(void* context, MIB_UNICASTIPADDRESS_ROW* row, MIB_NOTIFICATION_TYPE type) {
        if (!row || (type != MibAddInstance && type != MibDeleteInstance)) return;
        auto& self = *static_cast<Watch*>(context);
        {
            std::lock_guard lock(self.m_mutex);
            ++self.m_changes;
            if (type == MibDeleteInstance && self.m_request && !self.m_closed && SameAddress(self.m_local, row->Address)) {
                self.m_lost = true;
                self.CloseLocked();
            }
        }
        self.m_changed.notify_all();
    }

    std::stop_token m_stop;
    std::mutex m_mutex;
    std::condition_variable_any m_changed;
    HINTERNET m_request = nullptr;  // the running attempt's request, not owned
    bool m_closed = false;          // m_request was closed here
    bool m_lost = false;            // ... because its address left
    SOCKADDR_INET m_local{};        // the address its connection goes out from, once known
    std::uint64_t m_changes = 0;
    NL_NETWORK_CONNECTIVITY_LEVEL_HINT m_level = NetworkConnectivityLevelHintUnknown;
    HANDLE m_hintNotify = nullptr, m_addressNotify = nullptr;
    std::optional<std::stop_callback<std::function<void()>>> m_onStop;  // last: gone first
};

// Closes a request unless its Watch has done so already.
struct RequestCloser {
    Watch* watch = nullptr;
    void operator()(HINTERNET h) const noexcept {
        if (h && !(watch && watch->Disarm())) WinHttpCloseHandle(h);
    }
};

struct Http {
    Internet session, connection;
    std::unique_ptr<std::remove_pointer_t<HINTERNET>, RequestCloser> request;  // closed first
    DWORD status = 0;
};

// `from` > 0 asks for the bytes from there on.
Result<Http> Open(const Request& wanted, std::uint64_t from, Watch& watch) {
    wchar_t host[256]{}, path[2048]{};
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof parts;
    parts.lpszHostName = host;
    parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
    parts.lpszUrlPath = path;  // with what follows it: "?..."
    parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(wanted.url.c_str(), 0, 0, &parts)) return Fail(ErrorText(Text::Get(IDS_NET_URL), GetLastError()));
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && !wanted.open) return Fail(Text::Get(IDS_NET_HTTPS_ONLY));

    Http http;
    http.session.reset(WinHttpOpen(nullptr, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!http.session) return Fail(ErrorText(L"WinHttpOpen", GetLastError()));
    WinHttpSetTimeouts(http.session.get(), 15'000, 15'000, 60'000, 60'000);
    // Where IPv6 leads nowhere, go over IPv4 at once; Windows 10 refuses the option.
    BOOL fast = TRUE;
    WinHttpSetOption(http.session.get(), WINHTTP_OPTION_IPV6_FAST_FALLBACK, &fast, sizeof fast);

    http.connection.reset(WinHttpConnect(http.session.get(), host, parts.nPort, 0));
    if (!http.connection) return Fail(ErrorText(Text::Get(IDS_NET_CONNECT), GetLastError()));
    http.request = {
        WinHttpOpenRequest(
            http.connection.get(), wanted.body.empty() ? L"GET" : L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            secure ? WINHTTP_FLAG_SECURE : 0),
        RequestCloser{&watch}};
    if (!http.request) return Fail(ErrorText(L"WinHttpOpenRequest", GetLastError()));
    watch.Arm(http.request.get());
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(http.request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof redirects);
    DWORD own = WINHTTP_DISABLE_COOKIES;  // the caller sends the ones it wants
    WinHttpSetOption(http.request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &own, sizeof own);

    const std::wstring headers = wanted.headers + (from ? std::format(L"Range: bytes={}-\r\n", from) : std::wstring());
    const DWORD size = static_cast<DWORD>(wanted.body.size());
    if (!WinHttpSendRequest(http.request.get(), headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), static_cast<DWORD>(headers.size()),
                            size ? const_cast<char*>(wanted.body.data()) : WINHTTP_NO_REQUEST_DATA, size, size, 0))
        return Fail(ErrorText(Text::Get(IDS_NET_REQUEST), GetLastError()));
    watch.Connected();
    DWORD length = sizeof http.status;
    constexpr DWORD kStatus = WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER;
    if (!WinHttpReceiveResponse(http.request.get(), nullptr) ||
        !WinHttpQueryHeaders(http.request.get(), kStatus, WINHTTP_HEADER_NAME_BY_INDEX, &http.status, &length, WINHTTP_NO_HEADER_INDEX))
        return Fail(ErrorText(Text::Get(IDS_NET_REQUEST), GetLastError()));
    return http;
}

// Hands the body over piece by piece until its end or until `take` fails.
Result<> ReadBody(HINTERNET request, std::stop_token stop, const std::function<Result<>(std::span<const std::uint8_t>)>& take) {
    std::vector<std::uint8_t> buffer(1u << 20);
    for (;;) {
        DWORD read = 0;
        const BOOL good = WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read);
        if (stop.stop_requested()) return Fail(Text::Get(IDS_CANCELED));
        if (!good) return Fail(ErrorText(Text::Get(IDS_NET_DOWNLOADING), GetLastError()));
        if (!read) return {};
        if (auto r = take(std::span(buffer).first(read)); !r) return r;
    }
}

struct Place {
    std::size_t chunk = 0;
    std::uint64_t at = 0;
};

// The first chunk that is missing or wrong in the file. All processors hash: 18 GB take seconds.
Place Good(HANDLE file, std::uint64_t present, const std::vector<Chunk>& chunks, std::stop_token stop) {
    std::vector<std::uint64_t> starts(chunks.size() + 1);
    for (std::size_t i = 0; i < chunks.size(); ++i) starts[i + 1] = starts[i] + chunks[i].bytes;
    const std::size_t whole = static_cast<std::size_t>(std::ranges::upper_bound(starts, present) - starts.begin()) - 1;
    std::atomic<std::size_t> next = 0, wrong = whole;
    const auto check = [&] {
        std::vector<std::uint8_t> bytes;
        Sha256 hash;
        for (std::size_t i; (i = next++) < wrong && !stop.stop_requested();) {
            bytes.resize(chunks[i].bytes);
            OVERLAPPED at{};
            at.Offset = static_cast<DWORD>(starts[i]);
            at.OffsetHigh = static_cast<DWORD>(starts[i] >> 32);
            DWORD read = 0;
            if (ReadFile(file, bytes.data(), chunks[i].bytes, &read, &at) && read == chunks[i].bytes && (hash.Update(bytes), hash.Finish() == chunks[i].sha256))
                continue;
            for (std::size_t seen = wrong; i < seen && !wrong.compare_exchange_weak(seen, i);) {}
        }
    };
    {
        std::vector<std::jthread> helpers;
        for (unsigned n = std::max(1u, std::thread::hardware_concurrency()); n-- > 1;) helpers.emplace_back(check);
        check();
    }
    return {wrong, starts[wrong]};
}

}  // namespace

Result<Answer> Fetch(const Request& request, std::size_t limit, std::stop_token stop) {
    Watch watch(stop, false);
    const auto once = [&]() -> Result<Answer> {
        auto http = Open(request, 0, watch);
        if (stop.stop_requested()) return Fail(Text::Get(IDS_CANCELED));
        if (!http) return Fail(http.error());
        if (http->status != 200) return Fail(Text::Format(IDS_NET_STATUS, http->status, request.url));
        Answer answer;
        wchar_t cookie[4096]{};
        if (DWORD size = sizeof cookie;
            WinHttpQueryHeaders(http->request.get(), WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, cookie, &size, WINHTTP_NO_HEADER_INDEX))
            answer.cookie = std::wstring(cookie).substr(0, std::wstring_view(cookie).find(L';'));
        auto read = ReadBody(http->request.get(), stop, [&](std::span<const std::uint8_t> bytes) -> Result<> {
            if (answer.body.size() + bytes.size() > limit) return Fail(Text::Get(IDS_NET_TOO_LARGE));
            answer.body.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            return {};
        });
        if (!read) return Fail(read.error());
        return answer;
    };
    auto answer = once();
    if (!answer && !stop.stop_requested()) answer = once();
    return answer;
}

Result<> Download(
    const Request& request, const fs::path& part, const std::vector<Chunk>& chunks, int attempts, const ProgressFn& progress, const LogFn& log,
    std::stop_token stop) {
    const std::uint64_t total = std::accumulate(chunks.begin(), chunks.end(), 0ull, [](std::uint64_t sum, const Chunk& chunk) { return sum + chunk.bytes; });
    std::error_code ignored;
    fs::create_directories(part.parent_path(), ignored);
    const FileHandle file(CreateFileW(part.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    LARGE_INTEGER size{};
    if (!file || !GetFileSizeEx(file.get(), &size)) return Fail(ErrorText(part.wstring(), GetLastError()));
    Place place = Good(file.get(), std::min<std::uint64_t>(static_cast<std::uint64_t>(size.QuadPart), total), chunks, stop);
    if (place.at) log(Text::Format(IDS_NET_RESUME, FormatBytes(place.at), FormatBytes(total)));
    Sha256 hash;               // of the chunk that is on its way
    std::uint32_t inside = 0;  // that much of it is there

    // Loads on from where it stopped.
    const auto attempt = [&](Watch& watch) -> Result<> {
        LARGE_INTEGER at;
        at.QuadPart = static_cast<LONGLONG>(place.at + inside);
        if (!SetFilePointerEx(file.get(), at, nullptr, FILE_BEGIN) || !SetEndOfFile(file.get())) return Fail(ErrorText(part.wstring(), GetLastError()));
        auto http = Open(request, place.at + inside, watch);
        if (!http) return Fail(http.error());
        if (at.QuadPart && http->status == 200) {  // the server knows no ranges
            place = {};
            (void)hash.Finish();  // begins anew
            inside = 0;
            at.QuadPart = 0;
            if (!SetFilePointerEx(file.get(), at, nullptr, FILE_BEGIN) || !SetEndOfFile(file.get())) return Fail(ErrorText(part.wstring(), GetLastError()));
        } else if (http->status != (at.QuadPart ? 206u : 200u)) {
            return Fail(Text::Format(IDS_NET_STATUS, http->status, request.url));
        }
        progress(place.at + inside, total);
        return ReadBody(http->request.get(), stop, [&](std::span<const std::uint8_t> bytes) -> Result<> {
            DWORD written = 0;
            if (!WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr))
                return Fail(ErrorText(part.wstring(), GetLastError()));
            while (!bytes.empty()) {
                if (place.chunk == chunks.size()) return Fail(Text::Get(IDS_NET_TOO_LARGE));
                const Chunk& chunk = chunks[place.chunk];
                const std::size_t take = std::min<std::size_t>(bytes.size(), chunk.bytes - inside);
                hash.Update(bytes.first(take));
                bytes = bytes.subspan(take);
                inside += static_cast<std::uint32_t>(take);
                if (inside != chunk.bytes) continue;
                inside = 0;
                if (hash.Finish() != chunk.sha256) return Fail(Text::Get(IDS_NET_DAMAGED));
                place = {place.chunk + 1, place.at + chunk.bytes};
            }
            progress(place.at + inside, total);
            return {};
        });
    };

    // An attempt during which the network changed is not counted: it goes on at once when only its
    // own address went away, and as soon as there is a network again when there was none.
    Watch watch(stop, true);
    for (int failures = 0; place.chunk < chunks.size();) {
        if (stop.stop_requested()) return Fail(Text::Get(IDS_CANCELED));
        const std::uint64_t changes = watch.Changes(), before = place.at + inside;
        Result<> last = attempt(watch);
        if (stop.stop_requested()) return Fail(Text::Get(IDS_CANCELED));
        if (place.chunk == chunks.size()) break;
        if (last) last = Fail(Text::Get(IDS_NET_INCOMPLETE));
        if (watch.Changes() != changes) {
            log(Text::Get(IDS_NET_CHANGED));
            if (watch.Lost() && !watch.Offline()) continue;
        } else {
            failures = place.at + inside > before ? 1 : failures + 1;
            if (failures > attempts) return last;
            log(Text::Format(IDS_NET_RETRY, last.error()));
        }
        if (watch.Offline()) log(Text::Get(IDS_NET_WAIT));
        watch.Pause(std::chrono::seconds(2) * failures);
    }
    progress(total, total);
    return {};
}

}  // namespace WM::Net
