// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/PipeServer.h"
#include <sddl.h>
#include <exception>
#include <iterator>

#pragma comment(lib, "advapi32.lib")

namespace WM {

Result<> PipeServer::Open(const std::wstring& name, const wchar_t* access, DWORD mode, Instance instance, HANDLE end) {
    constexpr DWORD kBuffer = 1u << 16;
    m_heard.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m_said.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!end) m_end.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    else if (!DuplicateHandle(GetCurrentProcess(), end, GetCurrentProcess(), m_end.put(), 0, FALSE, DUPLICATE_SAME_ACCESS)) return Fail(ErrorText(name, GetLastError()));
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!m_heard || !m_said || !m_end || !ConvertStringSecurityDescriptorToSecurityDescriptorW(access, SDDL_REVISION_1, &descriptor, nullptr))
        return Fail(ErrorText(name, GetLastError()));
    SECURITY_ATTRIBUTES attributes{sizeof attributes, descriptor, FALSE};
    m_pipe.reset(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (instance == Instance::Another ? 0 : FILE_FLAG_FIRST_PIPE_INSTANCE),
                                  mode | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, instance == Instance::Only ? 1 : PIPE_UNLIMITED_INSTANCES, kBuffer, kBuffer, 0, &attributes));
    const DWORD error = GetLastError();
    LocalFree(descriptor);
    if (!m_pipe) return Fail(ErrorText(name, error));
    return {};
}

bool PipeServer::Finish(BOOL started, OVERLAPPED& request, DWORD& bytes) const {
    if (!started && GetLastError() != ERROR_IO_PENDING) return false;
    const HANDLE waits[]{m_end.get(), request.hEvent};
    if (WaitForMultipleObjects(static_cast<DWORD>(std::size(waits)), waits, FALSE, INFINITE) == WAIT_OBJECT_0) CancelIoEx(m_pipe.get(), &request);
    return GetOverlappedResult(m_pipe.get(), &request, &bytes, TRUE) != FALSE;
}

bool PipeServer::Accept() const {
    while (WaitForSingleObject(m_end.get(), 0) == WAIT_TIMEOUT) {
        OVERLAPPED request{};
        request.hEvent = m_heard.get();
        DWORD bytes = 0;
        const BOOL connected = ConnectNamedPipe(m_pipe.get(), &request);
        if (connected || GetLastError() != ERROR_NO_DATA) return (!connected && GetLastError() == ERROR_PIPE_CONNECTED) || Finish(connected, request, bytes);
        if (!DisconnectNamedPipe(m_pipe.get())) return false;  // that client came and went before it was let in: the next one
    }
    return false;
}

DWORD PipeServer::Read(std::span<std::byte> data) const {
    OVERLAPPED request{};
    request.hEvent = m_heard.get();
    DWORD bytes = 0;
    return Finish(ReadFile(m_pipe.get(), data.data(), static_cast<DWORD>(data.size()), nullptr, &request), request, bytes) ? bytes : 0;
}

bool PipeServer::Write(std::span<const std::byte> data) const {
    OVERLAPPED request{};
    request.hEvent = m_said.get();
    DWORD bytes = 0;
    return Finish(WriteFile(m_pipe.get(), data.data(), static_cast<DWORD>(data.size()), nullptr, &request), request, bytes) && bytes == data.size();
}

bool PipeServer::FromAdministrator() const {
    if (!ImpersonateNamedPipeClient(m_pipe.get())) return false;
    KernelHandle token;
    const bool opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, token.put()) != FALSE;
    if (!RevertToSelf()) std::terminate();  // no thread of ours goes on with the rights of a stranger
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof sid;
    BOOL member = FALSE;
    return opened && CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &size) && CheckTokenMembership(token.get(), sid, &member) && member;
}

}  // namespace WM
