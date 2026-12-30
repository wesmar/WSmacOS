// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Inventory.h"
#include "support/Handle.h"
#include "support/Settings.h"
#include "support/Text.h"
#include <cfgmgr32.h>
#include <setupapi.h>
#include <newdev.h>
#include <initguid.h>
#include <devpkey.h>
#include <ntddser.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <span>
#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "newdev.lib")

namespace WM::Usb {
namespace {

constexpr wchar_t kTaken[] = L"UsbTaken";  // the setting with what Windows has to get back

// winusb.inf of Windows has a section just for this: only administrators can open such a device.
constexpr wchar_t kInf[] = L"\\INF\\winusb.inf", kForMachines[] = L"VMREDIR", kPlain[] = L"WINUSB", kService[] = L"WINUSB";
constexpr GUID kRedirected{0x92EC86E3, 0x6F40, 0x4BE2, {0x9F, 0xFC, 0xE3, 0xA0, 0x54, 0x20, 0x73, 0xEC}};
constexpr GUID kAnyUsb{0xA5DCBF10, 0x6530, 0x11D2, {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};
constexpr GUID kAnyHid{0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
wchar_t kUsbDevices[] = L"{88BAE032-5A81-49F0-BC3D-A4FF138216D6}";  // the class of that file

bool Same(std::wstring_view a, std::wstring_view b) {
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}
template <std::size_t N>
bool OneOf(std::wstring_view text, const std::array<const wchar_t*, N>& all) {
    return std::ranges::any_of(all, [&](const wchar_t* one) { return Same(text, one); });
}

std::vector<std::wstring> Split(const std::vector<wchar_t>& list) {
    std::vector<std::wstring> items;
    for (const wchar_t* item = list.data(); item < list.data() + list.size() && *item; item += items.back().size() + 1) items.emplace_back(item);
    return items;
}

// A property of a device; a list has its items one after the other, each with a zero.
std::vector<wchar_t> Property(DEVINST node, const DEVPROPKEY& key) {
    DEVPROPTYPE type = 0;
    ULONG size = 0;
    if (CM_Get_DevNode_PropertyW(node, &key, &type, nullptr, &size, 0) != CR_BUFFER_SMALL) return {};
    std::vector<wchar_t> value(size / sizeof(wchar_t) + 2);
    if (CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<BYTE*>(value.data()), &size, 0) != CR_SUCCESS) return {};
    return value;
}
std::wstring Words(DEVINST node, const DEVPROPKEY& key) {
    const auto value = Property(node, key);
    return value.empty() ? std::wstring() : std::wstring(value.data());
}

std::wstring Path(const std::wstring& id, const GUID& kind) {
    std::wstring device = id;
    GUID guid = kind;
    ULONG size = 0;
    if (CM_Get_Device_Interface_List_SizeW(&size, &guid, device.data(), CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || size == 0) return {};
    std::vector<wchar_t> list(size + 1);
    if (CM_Get_Device_Interface_ListW(&guid, device.data(), list.data(), size, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) return {};
    return list.data();
}

std::wstring IdOf(DEVINST node) {
    std::array<wchar_t, MAX_DEVICE_ID_LEN> id{};
    CM_Get_Device_IDW(node, id.data(), static_cast<ULONG>(id.size()), 0);
    return id.data();
}

// Everything under a device, itself first.
void Below(DEVINST node, std::vector<DEVINST>& all) {
    all.push_back(node);
    DEVINST child = 0;
    for (CONFIGRET found = CM_Get_Child(&child, node, 0); found == CR_SUCCESS; found = CM_Get_Sibling(&child, child, 0)) Below(child, all);
}

std::optional<UINT16> Number(std::wstring_view id, std::wstring_view after) {
    const std::size_t at = id.find(after);
    if (at == id.npos || at + after.size() + 4 > id.size()) return std::nullopt;
    std::string digits;
    for (const wchar_t c : id.substr(at + after.size(), 4)) digits.push_back(static_cast<char>(c));
    UINT16 number = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number, 16);
    return error == std::errc{} && end == digits.data() + digits.size() ? std::optional(number) : std::nullopt;
}

std::optional<Found> Look(DEVINST node, const std::wstring& id, bool inside) {
    static constexpr std::array kHubs{L"USBHUB", L"USBHUB3", L"UsbHub4"};
    static constexpr std::array kNotFor{L"Keyboard", L"Mouse", L"Camera", L"Image", L"SmartCardReader", L"MEDIA", L"AudioEndpoint", L"Biometric"};
    const auto vendor = Number(id, L"VID_"), product = Number(id, L"PID_");
    const std::wstring service = Words(node, DEVPKEY_Device_Service);
    if (!vendor || !product || OneOf(service, kHubs)) return std::nullopt;
    if (const auto policy = Property(node, DEVPKEY_Device_RemovalPolicy); !inside && (policy.empty() || policy.front() == CM_REMOVAL_POLICY_EXPECT_NO_REMOVAL))
        return std::nullopt;

    Found found{
        .kind = Found::Kind::Whole, .id = id, .name = Words(node, DEVPKEY_Device_BusReportedDeviceDesc), .path = {}, .vendor = *vendor, .product = *product};
    for (const DEVPROPKEY* const key : {&DEVPKEY_Device_FriendlyName, &DEVPKEY_Device_DeviceDesc})
        if (found.name.empty()) found.name = Words(node, *key);
    std::vector<DEVINST> parts;
    Below(node, parts);
    for (const DEVINST part : parts) {
        const auto hardware = Split(Property(part, DEVPKEY_Device_HardwareIds));
        if (std::ranges::any_of(hardware, [](const std::wstring& one) { return Same(one, L"HID_DEVICE_UP:F1D0_U:0001"); })) {
            found.kind = Found::Kind::Key;
            found.path = Path(IdOf(part), kAnyHid);
            return found;
        }
    }
    for (const DEVINST part : parts) {
        const std::wstring kind = Words(part, DEVPKEY_Device_Class);
        if (!inside && OneOf(kind, kNotFor)) return std::nullopt;
        if (Same(kind, L"Ports"))
            if (std::wstring path = Path(IdOf(part), GUID_DEVINTERFACE_COMPORT); !path.empty()) {
                found.kind = Found::Kind::Serial;
                found.path = std::move(path);
                if (std::wstring name = Words(part, DEVPKEY_Device_FriendlyName); !name.empty()) found.name = std::move(name);  // it has the number of the port
                return found;
            }
        found.storage = found.storage || Same(kind, L"DiskDrive");
    }
    if (!Same(service, kService)) return found;
    found.path = Path(id, kRedirected);
    if (found.path.empty()) found.path = Path(id, kAnyUsb);
    return found;
}

struct DeviceSet {
    HDEVINFO value = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    SP_DEVINFO_DATA device{.cbSize = sizeof(SP_DEVINFO_DATA)};
    bool found;
    explicit DeviceSet(const std::wstring& id) : found(value != INVALID_HANDLE_VALUE && SetupDiOpenDeviceInfoW(value, id.c_str(), nullptr, 0, &device)) {}
    ~DeviceSet() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
    DeviceSet(const DeviceSet&) = delete;
    DeviceSet& operator=(const DeviceSet&) = delete;
};

// The entry of winusb.inf that is made for machines, or the plain one of an older Windows.
std::optional<SP_DRVINFO_DATA_W> Driver(DeviceSet& set) {
    std::optional<SP_DRVINFO_DATA_W> plain;
    SP_DRVINFO_DATA_W entry{.cbSize = sizeof(SP_DRVINFO_DATA_W)};
    for (DWORD i = 0; SetupDiEnumDriverInfoW(set.value, &set.device, SPDIT_CLASSDRIVER, i, &entry); ++i) {
        SP_DRVINFO_DETAIL_DATA_W detail{.cbSize = sizeof(SP_DRVINFO_DETAIL_DATA_W)};
        if (!SetupDiGetDriverInfoDetailW(set.value, &set.device, &entry, &detail, sizeof detail, nullptr) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            continue;
        const std::wstring_view section = detail.SectionName;
        if (section.starts_with(kForMachines)) return entry;
        if (section.starts_with(kPlain) && !plain) plain = entry;
    }
    return plain;
}

Result<> Install(DeviceSet& set, SP_DRVINFO_DATA_W* driver) {
    BOOL restart = FALSE;
    const bool good = DiInstallDevice(nullptr, set.value, &set.device, driver, 0, &restart) != FALSE;
    if (good && !restart) return {};
    return Fail(good ? Text::Get(IDS_ERR_USB_IN_USE) : ErrorText(Text::Get(IDS_ERR_USB_DRIVER), GetLastError()));
}

}  // namespace

std::vector<Found> Inventory(bool inside) {
    std::vector<Found> all;
    ULONG size = 0;
    constexpr ULONG kWhich = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    if (CM_Get_Device_ID_List_SizeW(&size, L"USB", kWhich) != CR_SUCCESS) return all;
    std::vector<wchar_t> list(size + 64);  // one may come in between
    if (CM_Get_Device_ID_ListW(L"USB", list.data(), static_cast<ULONG>(list.size()), kWhich) != CR_SUCCESS) return all;
    for (std::wstring& id : Split(list)) {
        DEVINST node = 0;
        if (id.contains(L"&MI_") || CM_Locate_DevNodeW(&node, id.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;
        if (auto found = Look(node, id, inside)) all.push_back(std::move(*found));
    }
    std::ranges::sort(all, {}, &Found::name);
    return all;
}

Result<> Take(const std::wstring& id) {
    DeviceSet set(id);
    if (!set.found) return Fail(ErrorText(Text::Get(IDS_ERR_USB_DRIVER), GetLastError()));
    auto taken = Settings::ReadList(kTaken);
    if (!std::ranges::contains(taken, id)) {
        taken.push_back(id);
        Settings::WriteList(kTaken, taken);
    }

    // As the Device Manager does it when a person picks the driver from its list: the class first, then all of the class in that file.
    SP_DEVINSTALL_PARAMS_W how{.cbSize = sizeof(SP_DEVINSTALL_PARAMS_W)};
    const auto listed = [&] {
        if (!SetupDiSetDeviceRegistryPropertyW(set.value, &set.device, SPDRP_CLASSGUID, reinterpret_cast<const BYTE*>(kUsbDevices), sizeof kUsbDevices) ||
            !SetupDiGetDeviceInstallParamsW(set.value, &set.device, &how) || !GetWindowsDirectoryW(how.DriverPath, MAX_PATH) ||
            wcscat_s(how.DriverPath, kInf) != 0)
            return false;
        how.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL;
        how.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
        return SetupDiSetDeviceInstallParamsW(set.value, &set.device, &how) && SetupDiBuildDriverInfoList(set.value, &set.device, SPDIT_CLASSDRIVER);
    };
    auto driver = listed() ? Driver(set) : std::nullopt;
    auto installed = driver ? Install(set, &*driver) : Fail(ErrorText(Text::Get(IDS_ERR_USB_DRIVER), GetLastError()));
    if (!installed) (void)Return(id);
    return installed;
}

Result<> Return(const std::wstring& id) {
    DeviceSet set(id);
    if (std::wstring device = id; set.found) {
        DEVINST node = 0;
        BOOL restart = FALSE;
        // Pulled out: forgotten, so that Windows chooses its driver when it comes back. Else that is done now,
        // and the plain driver for everything is never the one it chooses.
        if (CM_Locate_DevNodeW(&node, device.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) DiUninstallDevice(nullptr, set.value, &set.device, 0, &restart);
        else if (auto installed = Install(set, nullptr); !installed) return installed;
    }
    auto taken = Settings::ReadList(kTaken);
    std::erase(taken, id);
    Settings::WriteList(kTaken, taken);
    return {};
}

void ReturnOthers(const std::vector<std::wstring>& kept) {
    for (const std::wstring& id : Settings::ReadList(kTaken))
        if (!std::ranges::contains(kept, id)) (void)Return(id);
}

}  // namespace WM::Usb
