// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/AtLogon.h"
#include "support/Config.h"
#include "support/Settings.h"
#include "support/Text.h"
#include "resources/resource.h"
#include <KnownFolders.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <comutil.h>
#include <algorithm>
#include <format>
#define SECURITY_WIN32
#include <security.h>

#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "comsuppw.lib")
#pragma comment(lib, "secur32.lib")

namespace WM::Setup::AtLogon {
namespace {

using Microsoft::WRL::ComPtr;

// COMPUTER\person
std::wstring Person() {
    wchar_t name[512]{};
    ULONG length = static_cast<ULONG>(std::size(name));
    return GetUserNameExW(NameSamCompatible, name, &length) ? std::wstring(name, length) : std::wstring();
}

// One for each person of this computer. A name of Windows has no character that a task cannot have, only the one in the middle.
constexpr std::wstring_view kName = L"WSmacOS at login of ";

std::wstring Name(std::wstring person) {
    std::ranges::replace(person, L'\\', L' ');
    return std::wstring(kName) + person;
}

HRESULT Tasks(ComPtr<ITaskFolder>& folder) {
    ComPtr<ITaskService> service;
    HRESULT result = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service));
    if (SUCCEEDED(result)) result = service->Connect(_variant_t(), _variant_t(), _variant_t(), _variant_t());
    return SUCCEEDED(result) ? service->GetFolder(_bstr_t(L"\\"), &folder) : result;
}

std::wstring Escaped(std::wstring_view text) {
    std::wstring out;
    for (const wchar_t c : text) c == L'&' ? out += L"&amp;" : c == L'<' ? out += L"&lt;" : c == L'>' ? out += L"&gt;" : out += c;
    return out;
}

// What a task has without a word about it is made for work that nobody waits for: it does not start on battery, it is ended
// when the charger is pulled out and after three days, and its programs come after all others.
std::wstring Description(const std::wstring& person) {
    return std::format(LR"(<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
<RegistrationInfo><Author>{0}</Author><Description>Starts macOS in the background. WSmacOS turns this on and off in its menu.</Description></RegistrationInfo>
<Triggers><LogonTrigger><UserId>{1}</UserId></LogonTrigger></Triggers>
<Principals><Principal id="Author"><UserId>{1}</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>
<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>4</Priority></Settings>
<Actions Context="Author"><Exec><Command>"{2}"</Command><Arguments>{3} {4}</Arguments></Exec></Actions>
</Task>)", Config::kAppTitle, Escaped(person), Escaped(ModulePath()), kStart, kOption);
}

}  // namespace

bool Possible() {
    std::error_code ignored;
    return Settings::Trial().empty() &&
           std::filesystem::equivalent(std::filesystem::path(ModulePath()).parent_path(), KnownFolder(FOLDERID_ProgramFiles) / Config::kAppTitle, ignored);
}

bool On() {
    ComPtr<ITaskFolder> folder;
    ComPtr<IRegisteredTask> task;
    VARIANT_BOOL enabled = VARIANT_FALSE;
    return SUCCEEDED(Tasks(folder)) && SUCCEEDED(folder->GetTask(_bstr_t(Name(Person()).c_str()), &task)) && SUCCEEDED(task->get_Enabled(&enabled)) && enabled;
}

Result<> Set(bool on) {
    const std::wstring person = Person(), name = Name(person);
    ComPtr<ITaskFolder> folder;
    ComPtr<IRegisteredTask> task;
    HRESULT result = Tasks(folder);
    if (SUCCEEDED(result)) {
        result = on ? folder->RegisterTask(
                          _bstr_t(name.c_str()), _bstr_t(Description(person).c_str()), TASK_CREATE_OR_UPDATE, _variant_t(), _variant_t(),
                          TASK_LOGON_INTERACTIVE_TOKEN, _variant_t(), &task)
                    : folder->DeleteTask(_bstr_t(name.c_str()), 0);
        if (!on && result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) result = S_OK;
    }
    return SUCCEEDED(result) ? Result<>{} : Fail(ErrorText(Text::Get(IDS_MI_AT_LOGON), static_cast<unsigned long>(result)));
}

void ForgetAll() {
    ComPtr<ITaskFolder> folder;
    ComPtr<IRegisteredTaskCollection> tasks;
    LONG count = 0;
    if (FAILED(Tasks(folder)) || FAILED(folder->GetTasks(TASK_ENUM_HIDDEN, &tasks)) || FAILED(tasks->get_Count(&count))) return;
    std::vector<std::wstring> own;
    for (LONG i = 1; i <= count; ++i) {
        ComPtr<IRegisteredTask> task;
        _bstr_t name;
        if (SUCCEEDED(tasks->get_Item(_variant_t(i), &task)) && SUCCEEDED(task->get_Name(name.GetAddress())) && name.length() &&
            std::wstring_view(name).starts_with(kName))
            own.emplace_back(name);
    }
    for (const std::wstring& name : own) folder->DeleteTask(_bstr_t(name.c_str()), 0);
}

}  // namespace WM::Setup::AtLogon
