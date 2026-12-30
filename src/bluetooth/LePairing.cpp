// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "bluetooth/LePairing.h"
#include "bluetooth/Bytes.h"
#include "bluetooth/Log.h"
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.h>
#include <algorithm>
#include <format>
#include <mutex>
#include <optional>

namespace WM::Bt {
using namespace winrt::Windows::Devices::Enumeration;
using winrt::Windows::Foundation::AsyncStatus;
using winrt::Windows::Foundation::Deferral;
using winrt::Windows::Foundation::IAsyncOperation;

namespace {

// Messages of the Security Manager (Core Vol 3 Part H 3.3), and its reasons to fail.
enum : std::uint8_t {
    kRequest = 0x01, kResponse = 0x02, kConfirm = 0x03, kRandom = 0x04, kFailed = 0x05, kEncryptionInformation = 0x06, kCentralIdentification = 0x07,
};
enum : std::uint8_t { kConfirmFailed = 0x04, kUnspecified = 0x08, kInvalidParameters = 0x0A };
constexpr std::uint8_t kDisplayOnly = 0x00, kNoInputNoOutput = 0x03, kBonding = 0x01, kProtected = 0x04, kEncryptionKey = 0x01;

bool Paired(DevicePairingResultStatus status) { return status == DevicePairingResultStatus::Paired || status == DevicePairingResultStatus::AlreadyPaired; }

}  // namespace

// The side of Windows. Its handlers may run after the pairing is over, and find this still there. Nothing of
// Windows is called under the lock: it waits for its handlers, and they wait for the lock.
struct LePairing::Windows {
    std::mutex lock;
    std::function<void()> wake;  // empty: nobody listens any more
    DevicePairingRequestedEventArgs asked{nullptr};  // for the number that the device shows
    Deferral answer{nullptr};  // Windows waits for it
    std::optional<DevicePairingResultStatus> done;
    DeviceInformationCustomPairing pairing{nullptr};
    winrt::event_token requested{};

    void Wake() const {
        if (wake) wake();
    }
    // Lets Windows go on: with the number, or without any, and then it gives up.
    void Answer(const winrt::hstring& number = {}) {
        Deferral waiting{nullptr};
        {
            const std::scoped_lock guard(lock);
            std::swap(waiting, answer);
        }
        if (!waiting) return;
        if (!number.empty()) asked.Accept(number);
        waiting.Complete();
    }
};

LePairing::LePairing(const LinkAddresses& peers, winrt::Windows::Devices::Bluetooth::BluetoothLEDevice device, SendFn send, std::function<void()> wake)
    : m_peers(peers), m_device(std::move(device)), m_send(std::move(send)), m_wake(std::move(wake)) {}

LePairing::~LePairing() { Fail(0); }

void LePairing::OnMessage(const std::vector<std::uint8_t>& message) {
    if (message.empty()) return;
    switch (message[0]) {
    case kRequest: return Begin(message);
    case kConfirm: return Confirm(message);
    case kRandom: return Random(message);
    case kFailed: return Fail(0);
    default: return;  // the keys of macOS: nothing to keep
    }
}

void LePairing::Begin(const std::vector<std::uint8_t>& request) {
    Fail(0);
    if (request.size() < m_request.size()) return Fail(kInvalidParameters);
    std::copy_n(request.begin(), m_request.size(), m_request.begin());
    m_step = Step::Windows;
    try {
        const auto pairing = m_device.DeviceInformation().Pairing();
        if (pairing.IsPaired() || !pairing.CanPair()) return Respond(false);
        Log("smp {:012X}: pairing in Windows", m_peers.peer);
        const auto windows = std::make_shared<Windows>();
        m_windows = windows;
        windows->wake = m_wake;
        windows->pairing = pairing.Custom();
        windows->requested = windows->pairing.PairingRequested([windows](const DeviceInformationCustomPairing&, const DevicePairingRequestedEventArgs& args) {
            if (args.PairingKind() == DevicePairingKinds::ConfirmOnly) return args.Accept();
            const Deferral waiting = args.GetDeferral();
            const std::scoped_lock guard(windows->lock);
            windows->asked = args;
            windows->answer = waiting;
            windows->Wake();
        });
        // Without the kinds that show a number here: macOS shows numbers of its own.
        windows->pairing.PairAsync(DevicePairingKinds::ConfirmOnly | DevicePairingKinds::ProvidePin)
            .Completed([windows](const IAsyncOperation<DevicePairingResult>& operation, AsyncStatus status) {
                auto result = DevicePairingResultStatus::Failed;
                try {
                    if (status == AsyncStatus::Completed) result = operation.GetResults().Status();
                } catch (const winrt::hresult_error&) {}
                const std::scoped_lock guard(windows->lock);
                windows->done = result;
                windows->Wake();
            });
    } catch (const winrt::hresult_error& e) {
        Log("smp {:012X}: Windows cannot pair: 0x{:08X}", m_peers.peer, static_cast<unsigned>(e.code()));
        Fail(kUnspecified);
    }
}

void LePairing::OnWindows() {
    if (!m_windows) return;
    bool asked = false;
    std::optional<DevicePairingResultStatus> done;
    {
        const std::scoped_lock guard(m_windows->lock);
        asked = m_windows->asked != nullptr;
        done = m_windows->done;
    }
    if (done) {
        Log("smp {:012X}: Windows pairing result {}", m_peers.peer, static_cast<int>(*done));
        if (!Paired(*done)) return Fail(m_step == Step::Typed ? kConfirmFailed : kUnspecified);
        if (m_step == Step::Windows) return Respond(false);
        if (m_step != Step::Typed) return Fail(kUnspecified);  // without the number: not what we were asked
        m_step = Step::Keys;
        m_send(Bytes().u8(kRandom).raw(m_random).take());
    } else if (asked && m_step == Step::Windows) {
        Log("smp {:012X}: the device shows a number, macOS asks for it", m_peers.peer);
        Respond(true);
    }
}

void LePairing::Respond(bool number) {
    m_number = number;
    // Bonding as requested, never Secure Connections; keys of 16 octets. This side gives its
    // encryption key, and nothing is asked of macOS.
    m_response = {
        kResponse,
        number ? kDisplayOnly : kNoInputNoOutput,
        0x00,
        static_cast<std::uint8_t>((m_request[3] & kBonding) | (number ? kProtected : 0)),
        0x10,
        0x00,
        static_cast<std::uint8_t>(m_request[6] & kEncryptionKey)};
    m_step = Step::Confirm;
    m_send({m_response.begin(), m_response.end()});
}

void LePairing::Confirm(const std::vector<std::uint8_t>& message) {
    if (m_step != Step::Confirm || message.size() < 1 + m_theirs.size()) return Fail(kUnspecified);
    std::copy_n(message.begin() + 1, m_theirs.size(), m_theirs.begin());
    m_step = Step::Random;
    RandomBytes(m_ours);
    m_send(Bytes().u8(kConfirm).raw(m_ours).take());
}

void LePairing::Random(const std::vector<std::uint8_t>& message) {
    Block theirs;
    if (m_step != Step::Random || message.size() < 1 + theirs.size()) return Fail(kUnspecified);
    std::copy_n(message.begin() + 1, theirs.size(), theirs.begin());
    const Confirmation proof(m_request, m_response, m_peers.ownRandom, m_peers.own, m_peers.peerRandom, m_peers.peer);
    std::uint32_t number = 0;
    if (m_number) {
        const auto found = proof.Passkey(m_theirs, theirs);
        if (!found) return Fail(kConfirmFailed);
        number = *found;
    } else if (proof.Confirm({}, theirs) != m_theirs) {
        return Fail(kConfirmFailed);
    }
    m_random = proof.Random(KeyOf(number), m_ours);
    // macOS encrypts with the short term key next, and gets the lasting one after that.
    if (!m_number) {
        m_step = Step::Keys;
        return m_send(Bytes().u8(kRandom).raw(m_random).take());
    }
    m_step = Step::Typed;
    m_windows->Answer(winrt::to_hstring(std::format("{:06}", number)));
}

// Also the end of a pairing that nobody goes on with: 0 = macOS knows.
void LePairing::Fail(std::uint8_t reason) {
    m_step = Step::None;
    if (const auto windows = std::exchange(m_windows, nullptr)) {
        {
            const std::scoped_lock guard(windows->lock);
            windows->wake = nullptr;
        }
        windows->Answer();
        if (windows->requested) windows->pairing.PairingRequested(windows->requested);
    }
    if (reason) m_send(Bytes().u8(kFailed).u8(reason).take());
}

// The long term key that macOS keeps in its bond.
void LePairing::OnEncrypted() {
    if (std::exchange(m_step, Step::None) != Step::Keys || !(m_response[6] & kEncryptionKey)) return;
    Block key{};
    RandomBytes(key);
    std::array<std::uint8_t, 10> name{};  // of the key
    RandomBytes(name);
    m_send(Bytes().u8(kEncryptionInformation).raw(key).take());
    m_send(Bytes().u8(kCentralIdentification).raw(name).take());
    Log("smp {:012X}: bonded with macOS", m_peers.peer);
}

}  // namespace WM::Bt
