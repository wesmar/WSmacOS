// WSmacOS © 2026 Marek Wesołowski - wesmar
// The machine's network adapter: an endpoint of the Host Compute Network (computenetwork.dll) on the
// "Default Switch", which Windows makes with Hyper-V. It gives the guest an address and DNS, and the
// way out through whatever connection Windows uses. Where Windows has none - it belongs to Hyper-V's
// own tools, which Windows Home lacks - this program makes a network of the same kind, which is gone
// when Windows restarts.
// The services of Windows behind it can lock themselves out for ever (seen on 2026-12-25), so nobody here waits for
// them without a limit.
#pragma once
#include "support/Common.h"
#include <Windows.h>
#include <string>

namespace WM::Vmm {

class Network {
public:
    // `mac`: the address of the adapter; empty: Windows picks one.
    Network(std::wstring mac, LogFn log) : m_mac(std::move(mac)), m_log(std::move(log)) {}
    ~Network() { Close(); }
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    // For every machine anew: an endpoint stays attached to the machine that had it, also after its
    // end. The address of the first one is kept, so the guest sees the same adapter after a restart.
    // When Windows does not answer, it ends the service that hangs. Then it may take a minute.
    Result<> Open();
    void Close() noexcept;
    // The network that this program made for want of a "Default Switch", if it did.
    static void RemoveOwn() noexcept;

    // For the machine's configuration.
    [[nodiscard]] const std::wstring& endpoint() const noexcept { return m_endpoint; }
    [[nodiscard]] const std::wstring& mac() const noexcept { return m_mac; }

private:
    GUID m_id{};
    std::wstring m_endpoint, m_mac;  // m_endpoint empty: there is none
    LogFn m_log;
};

}  // namespace WM::Vmm
