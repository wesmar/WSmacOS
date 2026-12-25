// WSmacOS © 2026 Marek Wesołowski - wesmar
// The server end of a named pipe for one client at a time. Its owner's threads wait in Accept,
// Read and Write, one thread in each; End, called from another one, ends them all.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <cstddef>
#include <span>
#include <string>

namespace WM {

class PipeServer {
public:
    // Whether other servers have the same name, each for a client of its own.
    enum class Instance { Only, FirstOfMany, Another };
    // `access` is an SDDL string: who may connect. `mode` is that of CreateNamedPipe. `end` is an
    // event that ends this server in place of End.
    Result<> Open(const std::wstring& name, const wchar_t* access, DWORD mode, Instance instance = Instance::Only, HANDLE end = nullptr);
    void End() const noexcept { if (m_end) SetEvent(m_end.get()); }
    // Signaled by End.
    [[nodiscard]] HANDLE ended() const noexcept { return m_end.get(); }

    [[nodiscard]] bool Accept() const;
    // The number of bytes; 0: the client is gone, or End was called.
    [[nodiscard]] DWORD Read(std::span<std::byte> data) const;
    [[nodiscard]] bool Write(std::span<const std::byte> data) const;
    // Whether the client runs with administrator rights. Asked after the first Read.
    [[nodiscard]] bool FromAdministrator() const;
    // The pipe is ready for the next client. Bytes the last one has not read are lost.
    void Drop() const noexcept { DisconnectNamedPipe(m_pipe.get()); }

private:
    bool Finish(BOOL started, OVERLAPPED& request, DWORD& bytes) const;

    FileHandle m_pipe;
    KernelHandle m_heard, m_said, m_end;
};

}  // namespace WM
