// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/Child.h"
#include "support/Text.h"
#include <array>
#include <memory>

namespace WM {
namespace {

// As CommandLineToArgvW takes it apart: a backslash counts twice in front of a quotation mark.
std::wstring Quoted(const std::wstring& text) {
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : text) {
        if (c == L'"') out.append(slashes + 1, L'\\');
        slashes = c == L'\\' ? slashes + 1 : 0;
        out += c;
    }
    return out.append(slashes, L'\\') + L'"';
}

}  // namespace

Result<Child> StartSelf(const std::vector<std::wstring>& arguments, const std::string& input) {
    std::wstring command = Quoted(ModulePath());
    for (const std::wstring& argument : arguments) command += L' ' + Quoted(argument);

    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    KernelHandle read, write, input_read, input_write;
    DWORD written = 0;
    if (!CreatePipe(read.put(), write.put(), &inherit, 0) || !SetHandleInformation(read.get(), HANDLE_FLAG_INHERIT, 0) ||
        !CreatePipe(input_read.put(), input_write.put(), &inherit, static_cast<DWORD>(input.size())) ||
        !SetHandleInformation(input_write.get(), HANDLE_FLAG_INHERIT, 0) ||
        (!input.empty() && !WriteFile(input_write.get(), input.data(), static_cast<DWORD>(input.size()), &written, nullptr)))
        return Fail(ErrorText(Text::Get(IDS_ERR_VM_START), GetLastError()));
    input_write.reset();
    // The graphics library writes its own diagnostics to stderr: nobody reads them here.
    const FileHandle nothing(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));

    // Only these handles go to the new process.
    std::array<HANDLE, 3> handles{input_read.get(), write.get(), nothing.get()};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    const auto storage = std::make_unique<std::byte[]>(size);
    const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.get());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return Fail(ErrorText(Text::Get(IDS_ERR_VM_START), GetLastError()));
    const std::unique_ptr<_PROC_THREAD_ATTRIBUTE_LIST, decltype(&DeleteProcThreadAttributeList)> cleanup(list, DeleteProcThreadAttributeList);
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(), sizeof handles, nullptr, nullptr))
        return Fail(ErrorText(Text::Get(IDS_ERR_VM_START), GetLastError()));

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input_read.get();
    startup.StartupInfo.hStdError = nothing.get();
    startup.StartupInfo.hStdOutput = write.get();
    startup.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(
            nullptr, command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | DETACHED_PROCESS, nullptr, nullptr,
            &startup.StartupInfo, &process))
        return Fail(ErrorText(Text::Get(IDS_ERR_VM_START), GetLastError()));
    CloseHandle(process.hThread);
    return Child{KernelHandle(process.hProcess), std::move(read), process.dwProcessId};
}

std::string ReadToEnd(const Child& child) {
    std::string text;
    std::array<char, 4096> buffer;
    for (DWORD read = 0; ReadFile(child.output.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read;)
        text.append(buffer.data(), read);
    return text;
}

}  // namespace WM
