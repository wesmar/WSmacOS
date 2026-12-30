// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "setup/Starter.h"
#include "setup/BootDisk.h"
#include "setup/Disks.h"
#include "support/Text.h"
#include <memory>

namespace WM::Setup {

Result<Vmm::Settings> Prepare(const Vmm::Store& store, bool recovery) {
    const Vmm::Files files(store.folder());
    std::error_code ignored;
    if (!std::filesystem::exists(files.systemDisk, ignored)) return Fail(Text::Get(IDS_DISK_NONE));
    const auto identity = Identity::Of(files.identity);
    if (!identity) return Fail(identity.error());
    const std::uint32_t memory = store.memoryForStart();
    const auto start = std::make_shared<BootDisk>(BootDisk::Machine{store.folder(), files.systemDisk, memory, store.processors()}, *identity);
    if (auto made = start->Make(recovery); !made) return Fail(made.error());

    Vmm::Settings settings;
    settings.disks = {files.bootDisk.wstring(), files.systemDisk.wstring()};
    settings.memoryMb = memory;
    if (memory < store.memoryMb()) settings.wantedMb = store.memoryMb();
    settings.processors = store.processors();
    settings.library = Vmm::GraphicsLibrary(store.folder()).wstring();
    settings.folder = store.folder();
    if (!recovery) settings.windowAgent = Vmm::BootFiles(store.folder()) / L"WindowAgent";
    settings.card = store.card();
    settings.guestState = files.uefi.wstring();
    settings.mac = identity->mac;
    const auto shared = [](const Vmm::Store& now) {
        return Vmm::Shared{
            .folders = now.folders(),
            .clipboard = now.clipboard(),
            .drive = now.drive(),
            .camera = now.camera(),
            .cards = now.cards(),
            .microphone = now.microphone(),
            .location = now.location(),
            .notices = now.notices(),
            .bluetooth = now.bluetooth(),
            .usb = now.usb()};
    };
    settings.shared = shared(store);
    settings.sharing = [shared] { return shared(Vmm::Store::Load()); };
    if (!recovery && Grown(files.systemDisk)) settings.script = kStretch;
    settings.keeps = [] { return Vmm::Store::Load().keeps(); };
    settings.restarting = [start] { return start->Make(); };
    settings.bluetooth = [start] { return start->bluetooth(); };
    settings.asked = [start] { return start->asked(); };
    settings.trouble = [start] { return start->trouble(); };
    settings.uncertain = [start] { return start->uncertain(); };
    settings.talks = [start] { return start->talks(); };
    settings.greeted = [start] { start->Greeted(); };
    return settings;
}

}  // namespace WM::Setup
