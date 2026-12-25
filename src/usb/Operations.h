// WSmacOS © 2026 Marek Wesołowski - wesmar
// Transfers of the guest that Windows carries out on an open device, each as one overlapped operation.
#pragma once
#include "support/Handle.h"
#include "usb/Peripheral.h"
#include <condition_variable>
#include <functional>
#include <unordered_set>

namespace WM::Usb {

class Operations {
public:
    // One operation. `data` is what goes to the device, or has room for what comes from it.
    struct One : OVERLAPPED {
        std::shared_ptr<const Transfer> transfer;  // none: the guest has given it up
        std::vector<BYTE> data;
    };
    using StartFn = std::function<BOOL(One&)>;  // begins it, as ReadFile does

    // `head`: bytes that Windows wants in front of the data, which the guest does not know.
    explicit Operations(FileHandle file, UINT32 head = 0);
    ~Operations();
    Operations(const Operations&) = delete;
    Operations& operator=(const Operations&) = delete;

    [[nodiscard]] explicit operator bool() const noexcept { return m_io != nullptr; }
    [[nodiscard]] HANDLE file() const noexcept { return m_file.get(); }
    void Start(std::shared_ptr<const Transfer> transfer, bool in, UINT32 length, const StartFn& start);
    void Abort(BYTE endpoint);  // see Peripheral::Abort
    void AbortAll();            // and waits until Windows has let go of all of them

private:
    void Done(One& one, ULONG error, ULONG_PTR bytes);

    const FileHandle m_file;
    const UINT32 m_head;
    PTP_IO m_io = nullptr;
    std::mutex m_lock;
    std::condition_variable m_none;
    std::unordered_set<One*> m_all;
};

}  // namespace WM::Usb
