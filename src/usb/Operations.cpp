// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "usb/Operations.h"
#include <algorithm>

namespace WM::Usb {

Operations::Operations(FileHandle file, UINT32 head) : m_file(std::move(file)), m_head(head) {
    if (!m_file) return;
    m_io = CreateThreadpoolIo(m_file.get(), [](PTP_CALLBACK_INSTANCE, PVOID self, PVOID operation, ULONG error, ULONG_PTR bytes, PTP_IO) {
        static_cast<Operations*>(self)->Done(*static_cast<One*>(static_cast<OVERLAPPED*>(operation)), error, bytes);
    }, this, nullptr);
}

Operations::~Operations() {
    if (!m_io) return;
    AbortAll();
    WaitForThreadpoolIoCallbacks(m_io, FALSE);
    CloseThreadpoolIo(m_io);
}

void Operations::AbortAll() {
    std::unique_lock guard(m_lock);
    for (One* const one : m_all) {
        one->transfer.reset();
        CancelIoEx(m_file.get(), one);
    }
    m_none.wait(guard, [this] { return m_all.empty(); });
}

void Operations::Start(std::shared_ptr<const Transfer> transfer, bool in, UINT32 length, const StartFn& start) {
    auto one = std::make_unique<One>();
    one->data.resize(static_cast<std::size_t>(m_head) + length);
    if (!in && length && !transfer->Read(0, one->data.data() + m_head, length)) return transfer->Finish(End::Broken, 0);
    one->transfer = transfer;
    One& begun = *one.release();
    {
        const std::scoped_lock guard(m_lock);
        m_all.insert(&begun);
    }
    StartThreadpoolIo(m_io);
    if (start(begun)) return;
    const DWORD error = GetLastError();
    if (error == ERROR_IO_PENDING) return;
    CancelThreadpoolIo(m_io);
    Done(begun, error, 0);
}

void Operations::Abort(BYTE endpoint) {
    const std::scoped_lock guard(m_lock);
    for (One* const one : m_all) {
        if (!one->transfer || one->transfer->endpoint != endpoint) continue;
        one->transfer.reset();
        CancelIoEx(m_file.get(), one);
    }
}

void Operations::Done(One& finished, ULONG error, ULONG_PTR bytes) {
    const std::unique_ptr<One> one(&finished);
    const std::scoped_lock guard(m_lock);
    if (const auto& transfer = one->transfer) {
        const bool in = transfer->endpoint ? (transfer->endpoint & 0x80) != 0 : transfer->setup.in();
        const UINT32 moved = static_cast<UINT32>(std::min<ULONG_PTR>(bytes, one->data.size())), size = moved - std::min(moved, m_head);
        if (error) transfer->Finish(error == ERROR_GEN_FAILURE ? End::Stalled : End::Broken, 0);
        else if (in && size && !transfer->Write(0, one->data.data() + m_head, size)) transfer->Finish(End::Broken, 0);
        else transfer->Finish(End::Good, size);
    }
    m_all.erase(one.get());
    if (m_all.empty()) m_none.notify_all();
}

}  // namespace WM::Usb
