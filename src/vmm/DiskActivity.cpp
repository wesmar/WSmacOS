// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "vmm/DiskActivity.h"
#include "support/Handle.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <algorithm>
#include <format>

#pragma comment(lib, "pdh.lib")

namespace WM::Vmm {

std::optional<std::uint64_t> ReadsFrom(std::wstring disk) {
    using Query = Unique<traits::NullIsInvalid<PDH_HQUERY, [](PDH_HQUERY query) noexcept { PdhCloseQuery(query); }>>;
    std::ranges::replace(disk, L'\\', L'-');  // the name it has there
    Query query;
    PDH_HCOUNTER counter = nullptr;
    PDH_RAW_COUNTER value{};
    if (PdhOpenQueryW(nullptr, 0, query.put()) != ERROR_SUCCESS ||
        PdhAddEnglishCounterW(query.get(), std::format(L"\\Hyper-V Virtual Storage Device({})\\Read Count", disk).c_str(), 0, &counter) != ERROR_SUCCESS ||
        PdhCollectQueryData(query.get()) != ERROR_SUCCESS || PdhGetRawCounterValue(counter, nullptr, &value) != ERROR_SUCCESS ||
        value.CStatus != PDH_CSTATUS_VALID_DATA)
        return std::nullopt;
    return static_cast<std::uint64_t>(value.FirstValue);
}

}  // namespace WM::Vmm
