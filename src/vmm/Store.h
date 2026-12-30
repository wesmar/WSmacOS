// WSmacOS © 2026 Marek Wesołowski - wesmar
// The folder that holds the parts of the virtual machine, and the size the user gave it.
#pragma once
#include "share/FolderDevice.h"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace WM::Vmm {

// The sizes offered.
inline constexpr std::uint32_t kMemorySizesGb[] = {4, 6, 8, 12, 16, 24, 32};
inline constexpr std::uint32_t kProcessorCounts[] = {1, 2, 4, 6, 8};

inline constexpr std::uint32_t kDiskSizesGb[] = {256, 512, 1024, 2048, 4096};

// What a machine gets when the user has not chosen: about half of the computer, Windows keeps the greater part.
[[nodiscard]] std::uint32_t DefaultMemoryMb();
[[nodiscard]] std::uint32_t DefaultProcessors();
// The memory for a start right now: less than wanted when the programs of Windows need so much that macOS would push
// them out to the drive. With far too little macOS waits for its memory until it panics.
[[nodiscard]] std::uint32_t FittingMemoryMb(std::uint32_t wanted);

// The names in the folder of a machine.
struct Files {
    explicit Files(const std::filesystem::path& folder);
    std::filesystem::path identity, bootDisk, systemDisk, uefi, start;
    std::filesystem::path setup, newDisk;  // only during the installation; this one becomes the system disk at its end
};

// In the file `start` of a machine: the version of its macOS.
inline constexpr wchar_t kVersion[] = L"version";

// What the boot disk is made of: the files of the program, or a folder "boot" in that of the machine.
[[nodiscard]] std::filesystem::path BootFiles(const std::filesystem::path& folder);
[[nodiscard]] std::filesystem::path GraphicsLibrary(const std::filesystem::path& folder);

// Not before the installation is complete: until then its disk is in the folder "setup".
[[nodiscard]] bool Installed(const std::filesystem::path& folder);

struct Part {
    enum class Id { Drivers, SystemDisk, Graphics } id;
    std::filesystem::path path;
    std::uint64_t bytes = 0;  // on the drive; 0: missing
    [[nodiscard]] bool present() const noexcept { return bytes != 0; }
};

class Store {
public:
    static Store Load();  // from the user's settings
    void SetFolder(const std::filesystem::path& folder);
    void SetMemory(std::uint32_t megabytes);  // 0: automatic, also below
    void SetProcessors(std::uint32_t count);
    void SetFolders(std::vector<Share::Wanted> folders);
    void SetCard(std::wstring id);
    void SetClipboard(bool shared);
    void SetDrive(bool mapped);
    void SetCamera(bool given);
    void SetMicrophone(bool given);
    void SetLocation(bool given);
    void SetNotices(bool given);
    void SetCards(bool given);
    void SetBluetooth(bool given);
    void SetUsb(const std::wstring& id, bool given);
    void SetKeeps(bool keeps);

    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return m_folder; }
    [[nodiscard]] std::uint32_t memoryMb() const { return m_memoryMb ? m_memoryMb : DefaultMemoryMb(); }
    [[nodiscard]] std::uint32_t memoryForStart() const { return FittingMemoryMb(memoryMb()); }
    [[nodiscard]] std::uint32_t processors() const { return m_processors ? m_processors : DefaultProcessors(); }
    [[nodiscard]] bool memoryAuto() const noexcept { return !m_memoryMb; }
    [[nodiscard]] bool processorsAuto() const noexcept { return !m_processors; }
    [[nodiscard]] const std::vector<Share::Wanted>& folders() const noexcept { return m_folders; }  // of Windows, for macOS
    [[nodiscard]] const std::wstring& card() const noexcept { return m_card; }  // Gpu::Card::id; empty: the library chooses
    [[nodiscard]] bool clipboard() const noexcept { return m_clipboard; }  // shared by Windows and macOS
    [[nodiscard]] bool drive() const noexcept { return m_drive; }          // the files of macOS have a drive letter in Windows
    [[nodiscard]] bool camera() const noexcept { return m_camera; }        // macOS has the cameras of Windows
    [[nodiscard]] bool microphone() const noexcept { return m_microphone; }
    [[nodiscard]] bool location() const noexcept { return m_location; }    // macOS learns where this computer is
    [[nodiscard]] bool notices() const noexcept { return m_notices; }      // the notifications of macOS come in Windows, too
    [[nodiscard]] bool cards() const noexcept { return m_cards; }          // and its smart card readers
    [[nodiscard]] bool bluetooth() const noexcept { return m_bluetooth; }
    [[nodiscard]] const std::vector<std::wstring>& usb() const noexcept { return m_usb; }  // and these USB devices, Usb::Found::id
    [[nodiscard]] bool keeps() const noexcept { return m_keeps; }  // macOS runs on when its window is closed
    [[nodiscard]] bool installed() const { return Installed(m_folder); }
    [[nodiscard]] std::wstring version() const;  // of macOS at its last start, "26.7.5 (25G450)"; empty: not known
    [[nodiscard]] std::vector<Part> Parts() const;  // drivers for macOS, system disk, graphics library

private:
    std::filesystem::path m_folder;
    std::uint32_t m_memoryMb = 0, m_processors = 0;
    std::vector<Share::Wanted> m_folders;
    std::vector<std::wstring> m_usb;
    std::wstring m_card;
    bool m_clipboard = true, m_drive = false, m_camera = true, m_microphone = true, m_location = true, m_notices = true, m_cards = false, m_bluetooth = false,
         m_keeps = false;
};

}  // namespace WM::Vmm
