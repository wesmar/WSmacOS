// WSmacOS © 2026 Marek Wesołowski - wesmar
// The cameras of Windows, each as a USB camera for macOS, for as long as Windows has them.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include "usb/Camera.h"
#include <cfgmgr32.h>
#include <map>
#include <thread>

namespace WM::Usb {

class Webcams {
public:
    using CameraFn = std::function<void(const std::shared_ptr<Camera>&)>;

    // Both are called by a thread of this object.
    Webcams(CameraFn come, CameraFn gone, LogFn log);
    ~Webcams();
    Webcams(const Webcams&) = delete;
    Webcams& operator=(const Webcams&) = delete;

private:
    void Work();
    void Look();

    const CameraFn m_come, m_gone;
    const LogFn m_log;
    const KernelHandle m_end{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, m_changed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    HCMNOTIFICATION m_news = nullptr;
    bool m_refused = false;  // Windows opened a camera to nobody at the last look, because of
    std::wstring m_consent;  // these privacy settings
    std::map<std::wstring, std::shared_ptr<Camera>> m_cameras;  // by the path of the device
    std::jthread m_worker;
};

}  // namespace WM::Usb
