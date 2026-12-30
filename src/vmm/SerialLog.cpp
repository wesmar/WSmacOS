// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/SerialLog.h"
#include <array>
#include <format>

namespace WM::Vmm {
namespace {

constexpr std::size_t kMostLines = 4000, kLongestLine = 1000;  // in our log, of one machine; a start has about 500

}  // namespace

Result<> SerialLog::Open(const std::wstring& file, LogFn log) {
    if (file.empty()) m_log = std::move(log);
    else if (m_file.reset(CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)); !m_file)
        return Fail(ErrorText(file, GetLastError()));
    std::wstring name = std::format(LR"(\\.\pipe\WSmacOS-serial-{})", GetCurrentProcessId());
    // The system, administrators and the group of all virtual machines, whose worker opens the pipe.
    if (auto opened = m_server.Open(name, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;S-1-5-83-0)", PIPE_TYPE_BYTE); !opened) return opened;
    m_name = std::move(name);
    m_thread = std::jthread([this] { Copy(); });
    return {};
}

std::wstring SerialLog::panic() const {
    const std::scoped_lock guard(m_lock);
    return m_panic;
}

void SerialLog::Copy() {
    std::array<std::byte, 4096> data;
    while (m_server.Accept()) {
        while (const DWORD bytes = m_server.Read(data)) {
            DWORD written = 0;
            if (m_file) (void)WriteFile(m_file.get(), data.data(), bytes, &written, nullptr);
            Tell({reinterpret_cast<const char*>(data.data()), bytes});
        }
        Tell("\n");  // the last words may lack the end of the line
        m_lines = 0;
        m_server.Drop();  // the machine is gone, the next one connects again
    }
}

void SerialLog::Tell(std::string_view text) {
    for (const char c : text) {
        if (c != '\n' && c != '\r') {
            if (m_line.size() < kLongestLine) m_line += c;
            continue;
        }
        if (m_line.empty()) continue;
        std::wstring line = FromUtf8(m_line);
        if (m_line.starts_with("panic(cpu")) {
            const std::scoped_lock guard(m_lock);
            m_panic = line;
        }
        m_line.clear();
        if (m_log && m_lines++ < kMostLines) m_log(L"kernel: " + std::move(line));
    }
}

}  // namespace WM::Vmm
