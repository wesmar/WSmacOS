// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "guest/AgentDevice.h"
#include "support/Text.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace WM::Guest {
namespace {

constexpr UINT16 kKind = 3;
enum : UINT16 { kReceive, kTransmit, kControlReceive, kControlTransmit, kQueues };
constexpr UINT32 kManyPorts = 1u << 1;  // the feature that gives a port its name

constexpr std::string_view kPort = "org.qemu.guest_agent.0";  // /dev/tty.<this> in macOS

struct Message {
    UINT32 port;
    UINT16 event, value;
};
enum Event : UINT16 { kDeviceReady, kPortAdd, kPortRemove, kPortReady, kConsolePort, kResize, kPortOpen, kPortName };

constexpr UINT32 kPart = 0x4000;            // the driver reads and writes as much at once
constexpr std::size_t kLongestLine = 1u << 24;
constexpr DWORD kGreetAgain = 100, kGreetLater = 1000, kPatience = 60'000;  // milliseconds

constexpr Pci::Identity kIdentity = Virtio::Identity(kKind, 0x07, 0x80, 0x07);  // class: communication, other

}  // namespace

AgentDevice::AgentDevice() : VirtioDevice(kIdentity, kQueues, kManyPorts) {}

AgentDevice::~AgentDevice() {
    if (m_end) SetEvent(m_end.get());
}

Result<> AgentDevice::Open() {
    m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_asked.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    m_listening.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_silent.reset(CreateEventW(nullptr, TRUE, TRUE, nullptr));
    m_answered.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!m_end || !m_asked || !m_listening || !m_silent || !m_answered) return Fail(ErrorText(Text::Get(IDS_ERR_DEVICE), GetLastError()));
    m_worker = std::jthread([this] { Work(); });
    return {};
}

UINT32 AgentDevice::ReadSettings(UINT64 offset) {
    constexpr UINT32 kSettings[]{0, 1};  // columns and rows, which are for a terminal; ports
    return offset / 4 < std::size(kSettings) ? kSettings[offset / 4] : 0;
}

void AgentDevice::Dropped() {
    m_messages.clear();
    if (m_listening) Listens(false);
}

// The agent opens its port and only then makes it a plain one: what arrives in between is lost
// without a trace. So it has to answer once before it gets a command. And it has to answer the last
// greeting: then it has read them all. The terminal between the driver and the agent holds 1020 bytes,
// and there is a gap in IOSerialFamily when it is full: the thread that fills it looks how much is in
// there and then notes that it waits for room. When the agent takes everything between the two, nobody
// wakes that thread any more, and macOS never hears us again. So it must never be full: a command is
// shorter than that, and the next one comes after the answer. Process hands over what is longer.
void AgentDevice::Greet() {
    m_greeting = true;
    m_in.clear();
    m_out = "\xFF" + Json::WriteLine(Json::Object{{L"execute", L"guest-sync"}, {L"arguments", Json::Object{{L"id", ++m_greetings}}}});
}

void AgentDevice::Listens(bool on) {
    m_greeting = m_heard = false;
    m_out.clear();
    m_in.clear();
    m_answer.clear();
    ResetEvent((on ? m_silent : m_listening).get());
    SetEvent((on ? m_listening : m_silent).get());
    if (!on) SetEvent(m_answered.get());  // with nothing: nobody will answer any more
}

void AgentDevice::Work() {
    SetThreadDescription(GetCurrentThread(), L"WSmacOS agent");
    const HANDLE events[]{m_end.get(), m_asked.get()};
    for (DWORD wait = INFINITE;;) {
        const DWORD event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, wait);
        if (event != WAIT_OBJECT_0 + 1 && event != WAIT_TIMEOUT) return;
        const auto guard = work();
        const ScopeExit next([&] { wait = !m_greeting ? INFINITE : m_heard ? kGreetLater : kGreetAgain; });
        if (!running()) continue;
        if (event == WAIT_TIMEOUT && m_greeting) Greet();
        if (Drain(kControlTransmit, [this](std::span<const BYTE> bytes) { Obey(bytes); })) Announce(kControlTransmit);
        if (Drain(kTransmit, [this](std::span<const BYTE> bytes) { Hear({reinterpret_cast<const char*>(bytes.data()), bytes.size()}); })) Announce(kTransmit);
        bool told = false;
        for (; !m_messages.empty() && Fill(kControlReceive, m_messages.front()); told = true) m_messages.pop_front();
        if (told) Announce(kControlReceive);
        for (told = false; !m_out.empty() && Fill(kReceive, m_out);) told = true;
        if (told) Announce(kReceive);
    }
}

// Takes what the driver put into a queue. True when it gave something back.
bool AgentDevice::Drain(UINT16 index, const std::function<void(std::span<const BYTE>)>& take) {
    bool taken = false;
    for (std::vector<BYTE> bytes; auto chain = queue(index).Take(memory()); taken = true) {
        bytes.resize(static_cast<std::size_t>(std::min<UINT64>(Virtio::Length(chain->request), kPart)));
        if (Virtio::Read(memory(), chain->request, 0, bytes.data(), static_cast<UINT32>(bytes.size()))) take(bytes);
        queue(index).Give(memory(), *chain, 0);
    }
    return taken || queue(index).broken();
}

// Puts as much of `bytes` as fits into the next buffer of the driver, and takes it off them.
bool AgentDevice::Fill(UINT16 index, std::string& bytes) {
    const auto chain = queue(index).Take(memory());
    if (!chain) return false;
    UINT32 size = static_cast<UINT32>(std::min<UINT64>(Virtio::Length(chain->answer), bytes.size()));
    if (!Virtio::Write(memory(), chain->answer, 0, bytes.data(), size)) size = 0;
    queue(index).Give(memory(), *chain, size);
    bytes.erase(0, size);
    return true;
}

void AgentDevice::Tell(UINT16 event, std::string_view more) {
    const Message message{0, event, 1};
    std::string bytes(reinterpret_cast<const char*>(&message), sizeof message);
    m_messages.push_back(bytes.append(more));
}

void AgentDevice::Obey(std::span<const BYTE> bytes) {
    Message message{};
    if (bytes.size() < sizeof message) return;
    std::memcpy(&message, bytes.data(), sizeof message);
    if (message.event == kDeviceReady && message.value) return Tell(kPortAdd);
    if (message.port != 0) return;
    if (message.event == kPortReady && message.value) return Tell(kPortName, kPort);
    if (message.event != kPortOpen) return;
    if (message.value) Greet();
    else Listens(false);
}

void AgentDevice::Hear(std::string_view bytes) {
    for (std::size_t end; (end = bytes.find('\n')) != bytes.npos; bytes.remove_prefix(end + 1)) {
        std::string line = std::exchange(m_in, {}).append(bytes.substr(0, end));
        const auto answer = Json::Parse(line);
        if (!answer || !answer->IsObject()) continue;
        // The answer to a greeting may come late: no command returns a number as small.
        if (const auto number = (*answer)[L"return"].UInt(); number && *number <= m_greetings) {
            m_heard = true;
            if (m_greeting && *number == m_greetings) Listens(true);
        } else if (!m_greeting) {
            m_answer = std::move(line);
            SetEvent(m_answered.get());
        }
    }
    if (m_in.size() + bytes.size() < kLongestLine) m_in.append(bytes);
}

Result<Json::Value> AgentDevice::Ask(std::wstring_view command, Json::Object arguments) {
    const std::scoped_lock one(m_one);
    const auto silent = [] { return Fail(Text::Get(IDS_NO_AGENT)); };
    Json::Object request{{L"execute", std::wstring(command)}};
    if (!arguments.empty()) request[L"arguments"] = std::move(arguments);
    std::string text = Json::WriteLine(request);
    if (text.size() > kLongest) return Fail(ErrorText(std::wstring(command), ERROR_BUFFER_OVERFLOW));
    {
        const auto guard = work();
        if (WaitForSingleObject(m_listening.get(), 0) != WAIT_OBJECT_0) return silent();
        m_answer.clear();
        ResetEvent(m_answered.get());
        m_out = std::move(text);
    }
    SetEvent(m_asked.get());
    const HANDLE events[]{m_end.get(), m_answered.get()};
    const DWORD event = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, kPatience);
    if (event == WAIT_TIMEOUT) {
        // Its answer may still come, and must not become that of the next command. To everybody here this is
        // the end of macOS, and a new start of it once the agent answers.
        {
            const auto guard = work();
            if (WaitForSingleObject(m_listening.get(), 0) == WAIT_OBJECT_0) {
                Listens(false);
                Greet();
            }
        }
        SetEvent(m_asked.get());
    }
    if (event != WAIT_OBJECT_0 + 1) return silent();
    std::string line;
    {
        const auto guard = work();
        line = std::exchange(m_answer, {});
    }
    if (line.empty()) return silent();
    const auto answer = Json::Parse(line);
    if (!answer) return Fail(answer.error());
    if (const Json::Value& error = (*answer)[L"error"]; error.IsObject()) return Fail(error.StringOr(L"desc", FromUtf8(line)));
    return (*answer)[L"return"];
}

}  // namespace WM::Guest
