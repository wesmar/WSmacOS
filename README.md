# WSmacOS

**Programs of macOS beside your Windows programs.** Open Safari, Notes or Terminal from the Start menu, and that program comes in
a window of its own, with its icon in the taskbar, its round corners and its shadow. Behind it is a complete macOS Tahoe 26, on
**pure Hyper-V**, with **Metal drawn by your own graphics card**. Its desktop is one click away when you want it, and out of sight
when you do not.

One native C++23 program does all of it: the windows, a command line and the host of the virtual machine. No QEMU, no Python,
no .NET. It loads macOS from Apple's servers, installs it without a question and starts it with **WSBoot**, a UEFI loader of my
own, 16,896 bytes long.

## The idea

A virtual machine usually gives you a second computer in a window, with a desktop, a menu and files of its own, and a border around it
that you cross all day. I wanted the programs without the border.

- **Windows stays your desktop.** Programs of macOS are where programs belong: in the Start menu, in the taskbar, on the desktop.
  Their notifications arrive in Windows, folders and the clipboard are shared, and Ctrl+C copies on both sides
- **Nothing is imitated.** A window shows what macOS draws, pixel for pixel. Its corners and its shadow are measured from macOS, its
  menus are the real ones, and closing it asks macOS, so unsaved work is safe
- **macOS stays whole.** It is the system from Apple's servers, with its updates, its Terminal and its Xcode command line tools.
  Work on its full desktop for an hour, or never look at it
- **Your graphics card does the drawing**, also for films, and rests when nobody looks: a desktop out of sight is drawn 15 times a
  second instead of 60 or 120

<div align="center">

![macOS Tahoe in a window of Windows 11: Safari, Terminal and the Dock](images/macos.webp)

*The other way to use it: the whole desktop of macOS Tahoe 26.7.5 in one window, drawn by the Arc 140V of a laptop*

</div>

> [!IMPORTANT]
> **WSmacOS is young.** I test it on two computers: one with an Intel Core Ultra 7 258V and Arc 140V,
> one with a Core i7-9750H and GeForce GTX 1650. The windows of single programs are new in 0.2.0 and were made and tried on the
> first. If your computer is different, you may be the first to try it there, and
> [a report](#when-something-does-not-work) helps either way.

**Download:** `WSmacOS.msi` or the portable `WSmacOS.zip` from the [latest release](https://github.com/wesmar/WSmacOS/releases/latest).
What is in it: [CHANGELOG.md](CHANGELOG.md). Pictures and measurements: [kvc.pl/wsmacos](https://kvc.pl/wsmacos).

<div align="center">

![A film of a start: the button Start in the window of WSmacOS, the desktop of macOS, a window with blur and moving layers, glass balls drawn with Metal](images/start.webp)

*From the button **Start** to Metal on the Arc 140V. The start of macOS runs four times faster here, the rest at its own speed.
The [film on kvc.pl](https://kvc.pl/wsmacos) has all 60 pictures a second, this copy 15*

</div>

## Quick start

1. Take `WSmacOS.msi` from the [releases](https://github.com/wesmar/WSmacOS/releases), or `WSmacOS.zip` to run it from a
   folder of your own, and start **WSmacOS**. **This PC** shows whether the computer can run macOS, and what to do if it cannot.
2. Press **Install…** and choose a user name and a password. About 19 GB come from Apple: 18.4 for the installer and 1 for
   Recovery. The installation itself then took 20 to 27 minutes on my two laptops and needs nobody at the keyboard.
3. macOS starts by itself when it is ready. Later starts show the Dock after 12 to 16 seconds. Updates of macOS install as
   on a Mac, in System Settings.
4. Open the Start menu of Windows. The folder **macOS** has the programs of the Mac, ready to be pinned to the taskbar. When macOS
   is off, a click there starts it first, and the window came after about half a minute on my Arc 140V.

**Your user in macOS.** The name and the password are your choice, none come with WSmacOS. This user is the administrator of
macOS, and macOS logs in with it by itself, unless you untick **Log in automatically** there. You change the password in
macOS, in **System Settings › Users & Groups**. At the next start macOS then shows its login window, where you type the new
one, and **Automatically log in as** on the same page of the settings brings the automatic login back.

For that login macOS keeps the password in the file `/etc/kcpassword`, hardly scrambled. This is Apple's own way. In macOS only
the administrator can read the file, but the disk of macOS is not encrypted: whoever can open `macos.vhdx` on your computer can
read it as well. So take a password that you use nowhere else, or do without the automatic login: then there is no such file.

```mermaid
%%{init: {"flowchart": {"curve": "basis"}} }%%
flowchart LR
    classDef mac fill:#0b2a5c,stroke:#60a5fa,stroke-width:2px,color:#eff6ff
    classDef own fill:#0c4a6e,stroke:#38bdf8,stroke-width:2px,color:#f0f9ff
    classDef win fill:#1f2937,stroke:#9ca3af,stroke-width:1.5px,color:#f3f4f6

    A(["Install…<br/>a user name and a password"]):::win --> B(["19 GB from Apple's servers<br/>signature checked"]):::win
    B --> D(["Apple's installer runs<br/>nobody at the keyboard"]):::mac
    D --> E(["the desktop of macOS<br/>your user, language, keyboard"]):::own
```

The same from a terminal:

```
WSmacOS.exe check
WSmacOS.exe install --user jane --password -
WSmacOS.exe start
WSmacOS.exe shell sw_vers
```

## What you need

| | |
|---|---|
| Windows | 64-bit, build 19041 or newer, with **Virtual Machine Platform** turned on |
| Processor | with AVX2, and with virtualization turned on in the UEFI settings |
| Memory | 16 GB |
| Drive | about 65 GB free during the installation, about 25 GB afterwards |
| Graphics | a card whose driver has Vulkan 1.3 |

I built and measured WSmacOS on Windows 11 Pro with an Intel Core Ultra 7 258V and Arc 140V, and on Windows 11 Home with a
Core i7-9750H, Intel UHD 630 and GeForce GTX 1650, where it chose the GeForce by itself. A user runs it on a
Core i5-1135G7 with Iris Xe ([#2](https://github.com/wesmar/WSmacOS/issues/2)). AMD processors have started macOS in
an emulator only, Zen 1 to Zen 5. A real AMD processor, AMD graphics cards and Windows 10 are meant to work and are
**not proven yet** - reports are welcome.

**Windows on ARM** is not supported: WSmacOS runs the macOS for Intel processors, and Hyper-V does not translate between
architectures. An ARM64 version would be a port of its own and needs people with such a PC - the
[release notes](https://github.com/wesmar/WSmacOS/releases/tag/latest) say why, and how you can help.

## What works

- **Programs of macOS in windows of their own**, among those of Windows: Safari beside Outlook, with its own icon in the taskbar,
  its round corners and its shadow. Open them from the Start menu, where they have the folder **macOS**, from the panel
  **Apps**, or pin them to the taskbar. The menu bar of the program lies above its window, and the left Alt key goes
  there. A film goes over the whole monitor and comes back into its window, as in a browser of Windows. The whole desktop
  of macOS is one click away, or stays hidden
- **Notifications of macOS** arrive in Windows, and a click opens the program they are from
- **Icons in Explorer** - a `.dmg` or `.pkg` shows the application inside, documents of Pages, Numbers and Keynote their first
  page
- **Metal 3** on the graphics card of the computer
- **Films** decoded by the card: H.264 and HEVC in every program, VP9 and AV1, the formats of YouTube, in Safari, Chrome and
  Firefox, up to 4K at 60 pictures a second. AV1 needs a card that has it, and Firefox loses pictures in 4K at 60.
  See for yourself: right-click a film on YouTube and choose *Stats for nerds*. YouTube shows there which format it sends,
  `av01` or `vp09`, and how many pictures were dropped
- **Films encoded** by the card: H.264 and HEVC for every program that asks macOS for its hardware encoder, and HEIC
  pictures, on Intel and NVIDIA cards alike
- **Sound and microphone**, network, keyboard, mouse and two-finger scrolling. The microphone of Windows is opened only while
  a program of macOS records, and the menu turns it off
- **Folders of Windows** in macOS, under `My Shared Files`. Git, compilers and databases work in them. Share a folder, make
  it read-only or take it back while macOS runs
- **Files of macOS in Windows** - your folder in macOS as a drive with a letter of its own, when you turn it on in the menu.
  The password for it is made anew at every start, and your own stays what it is
- **One clipboard** for Windows and macOS, for text, pictures and files. Copy files in Explorer and paste them in Finder, or
  the other way round. Or drag them from Explorer into macOS: onto the desktop, the Dock, or the window of a Mac program,
  into a letter, a page or a folder. It works the other way too: drag files and folders out of Finder and let them go on
  the desktop of Windows, in Explorer or in any program that takes files
- **Full screen** - Alt+Enter, for the desktop of macOS and for the window of a single program. The same keys lead back
- **Apps of macOS** in a panel of the window: open them, give them a shortcut on the desktop of Windows, or drop a
  `.dmg`, `.pkg` or `.zip` there to install it. A double click on a `.dmg` or `.pkg` does the same. macOS checks who signed
  it, and you are asked when it is not trusted
- **The cameras of Windows** in FaceTime, Photo Booth and every other program, and **readers for smart cards and NFC** when you
  turn them on. They stay with Windows, and are opened when a program of macOS asks for them
- **USB devices** - give one to macOS in the menu, and take it back. Until then it is gone from Windows. If the program was
  killed in between, the device returns the next time WSmacOS is opened
- **Bluetooth**, when you turn it on: macOS finds devices, pairs and talks with them through the Bluetooth of Windows, with no
  USB adapter. It is meant for programs that talk to a device. Headphones, keyboards and mice stay with Windows and
  work in macOS through it, as they do without
- **Location** - Maps, Weather and other programs of macOS know where you are, from the location of Windows. Turn on Location
  Services in macOS, under **System Settings > Privacy & Security**. Windows is not asked before that, and macOS asks you for
  each program
- **A small live picture of macOS** in the window of WSmacOS - always while macOS is being installed, later when you want it
- **Macs move and grow** - take macOS to another folder or drive, or let it use more of the drive, in the menu **Machine**.
  Its disk is a file that is as large as what macOS has in it, and it shrinks when you delete something there
- **Memory and processors** choose themselves, about half of what the computer has, and less memory on a day when Windows
  has little left. You can set both
- **macOS with Windows** - when you turn it on in the menu, macOS starts in the background as you log in, and its programs open
  without the wait for its start. While nobody uses it there, it takes about 3 % of one core on my Core Ultra 7 258V, and the
  memory you gave it
- **An icon in the notification area** while macOS runs, with all of this in its menu
- **Hide macOS** - its window goes away and macOS runs on, until you press **Show macOS**
- **Updates of WSmacOS** - it looks at every start and once a day whether there is a new version, and installs it when you press **Update**.
  You can turn that off in the menu **Help**
- **Commands** - `WSmacOS.exe shell` runs a program of macOS in the terminal of Windows, as `wsl` does for Linux
- **Sleep and hibernation** - when Windows goes to sleep or hibernates, macOS waits, and goes on with the right time when
  Windows is back. After 46 minutes of hibernation with macOS running, its network and the drive were there at once
- **A clean end** - closing the window asks macOS to turn off, unsaved work is asked about, and Windows waits for it when
  it shuts down itself. When a program of macOS does not end, you see which one
- **Alt+Tab switches between the windows of Windows**, also out of macOS. All other keys go to macOS while the window with its
  desktop is active, and the Windows key is Command there. Ctrl+Alt+Win gives them back to Windows until you click into macOS
  again
- **Keys in the window of a single program** are those of Windows: Ctrl is Command, so Ctrl+C copies, Ctrl+W closes a window
  and Ctrl+Q ends the program. Alt+F4 closes a window too. In a terminal Ctrl stays Control, and the Windows key always belongs
  to Windows
- **21 languages**, light and dark. A language is one text file in the folder `language`, so a better word for yours is
  a small change that anybody can send

<div align="center">

![The window of WSmacOS: macOS is running, facts about this PC, the components and the applications of macOS](images/window.webp)

*The window of WSmacOS with the applications of macOS beside it*

</div>

## What does not, yet

More than one display.
FileVault cannot be turned on. iCloud, iMessage, FaceTime and the App Store depend on Apple and are not promised.
iPhone Mirroring does not work: Apple asks for a Mac with its T2 or Apple Silicon chip, which a virtual machine does not have.

**The numbers of your Mac.** Every macOS of WSmacOS gets a serial number, a number of the main board, a UUID and a network
address of its own, made by chance on your computer. The serial numbers begin with `WSM`, so they belong to no Mac of Apple.
iMessage and FaceTime may not be activated with them: on my laptop Apple's server took the account and refused iMessage.

If you have a Mac of your own, you can give macOS its numbers instead: under **My own Mac…** in the window of the
installation, or later, while macOS is off:

```
WSmacOS.exe identity
WSmacOS.exe identity --serial <number> --board <number> --uuid <uuid> --mac <address>
```

The first line shows the numbers that macOS has now. A Mac with an Intel processor tells you its own in the Terminal: serial number,
main board, UUID and network address.

```
ioreg -rd1 -c IOPlatformExpertDevice | grep IOPlatformSerialNumber
nvram 4D1EDE05-38C7-4A6A-9CC6-4BCCA8B38C14:MLB
ioreg -rd1 -p IODeviceTree -n platform | grep '"system-id" ='
networksetup -getmacaddress en0
```

The UUID is the `system-id`, 32 digits as they stand there. The *Hardware UUID* of System Information is a different one: macOS
computes it from the `system-id`.

Please take only the numbers of a Mac that is yours. WSmacOS looks at their form and nothing else, and always presents itself as
an iMac20,1, so it stays Apple's decision. I have not tried it with the numbers of a real Mac. Sign out of your Apple account
before you change the UUID of an installed macOS, because macOS then takes itself for another computer.

Homebrew's installer stops on every Mac without Apple Silicon, so it does here. [MacPorts](https://www.macports.org) works.

## What I measured

On the laptop with the Core Ultra 7 258V and Arc 140V, unless it says otherwise.

| | |
|---|---|
| Moving desktop, with a compiler busy beside it | 15,001 pictures in 250 seconds, 60.0 a second, not one late |
| Memory copied for each picture | 90 MB before my changes to the graphics library, 1.73 MB after them |
| Interrupts of the graphics device in one run of 94 minutes, GTX 1650 | 700,319 sent, 700,319 delivered |
| Decoding of films, compared bit by bit | H.264 21 of 21, HEVC 29 of 29, VP9 16 of 16, AV1 35 of 35 |
| 4K film at 60 pictures a second in Safari | 10 % of one processor core, 115 to 120 % without the graphics card |
| Encoding a 1080p film in macOS, H.264 / HEVC | GTX 1650: 120 / 85 pictures a second, Arc 140V: 50-80 / 45-75, on the processor: 34 / 6 |
| From a command of Metal in macOS to the graphics library | 5 to 14 microseconds, 31 to 35 before Hyper-V woke the library by itself |
| Reading files of the system | 670 MB a second, 330 before macOS got a faster SHA-256 from me |
| Apple's 9x9 filter for a colour picture, 0.1.3 against 0.1.2 | 12 times faster on the Arc 140V, 4 to 5 times on a UHD 630 |
| macOS as a drive in Windows, laptop with the GTX 1650 | 622 MB a second written, 536 read |
| Start of Recovery | 6.6 seconds until macOS answers |
| Size of the boot loader | 16,896 bytes |

## When something does not work

**Help › Save a report for support**, or `WSmacOS.exe report`, puts a ZIP file on your desktop. It has the logs of the last
starts, facts about your processor, graphics card, driver and Windows, what Windows noted about the virtual machine and,
when macOS runs, how its drivers do. Your name, the name of the computer and its addresses are taken out, and nothing is
sent: open it, look, and attach it to an issue here. Please do that also when everything works on an AMD or NVIDIA
computer.

The logs themselves are in `%LOCALAPPDATA%\WSmacOS\Logs`, one file for each run. Old ones are deleted by themselves, 16 MB
in all is the most they take. When the kernel of macOS stops with a panic, its whole report is in there too, and macOS
starts again by itself.

## How it works

```mermaid
%%{init: {"flowchart": {"curve": "basis"}} }%%
flowchart TB
    classDef mac fill:#0b2a5c,stroke:#60a5fa,stroke-width:2px,color:#eff6ff
    classDef own fill:#0c4a6e,stroke:#38bdf8,stroke-width:2px,color:#f0f9ff
    classDef win fill:#1f2937,stroke:#9ca3af,stroke-width:1.5px,color:#f3f4f6

    subgraph VM["Virtual machine of Hyper-V"]
        APP(["programs of macOS<br/>Metal · VideoToolbox · files"]):::mac
        KEXT(["drivers<br/>graphics · Hyper-V · folders"]):::own
        AGENT(["Apple's agent for<br/>virtual machines"]):::mac
    end
    subgraph WIN["Windows"]
        EXE(["WSmacOS.exe<br/>PCI devices of its own"]):::own
        DLL(["WSmacOS.dll<br/>Metal to Vulkan"]):::own
        HCS(["Host Compute System<br/>disk · network · processors"]):::win
        CARD(["your graphics card<br/>Vulkan · Direct3D 11 video"]):::win
        REST(["files · sound · cameras<br/>USB · Bluetooth"]):::win
    end
    style VM fill:#0b1220,stroke:#334155,color:#cbd5e1
    style WIN fill:#0b1220,stroke:#334155,color:#cbd5e1
    APP --> KEXT
    KEXT <-->|"shared memory, doorbells, interrupts"| EXE
    KEXT <-->|"VMBus"| HCS
    AGENT <-->|"commands, applications"| EXE
    EXE --> DLL --> CARD
    EXE --> REST
```

WSmacOS asks the Host Compute System, the part of Windows that also runs WSL, for a virtual machine. Then it puts devices of
its own into it through Microsoft's Host Device Virtualization interface: graphics, keyboard, pointer, sound, shared folders
and a USB 3 controller. To macOS they are PCI devices. On the Windows side they are ordinary code in an ordinary program.

Measurements, decisions and open questions are in [ARCHITECTURE.md](ARCHITECTURE.md), and the story with what broke on the
way is at [kvc.pl/repositories/wsmacos](https://kvc.pl/repositories/wsmacos).

### Graphics

Programs of macOS talk Metal. The drivers in macOS put their commands into shared memory and ring a doorbell, Hyper-V wakes the
library directly, and the library translates them to Vulkan on your card. The translation comes from
[reims-vgpu](https://github.com/steelbrain/reims-vgpu) and its shader translator
[metal2vulkan](https://github.com/steelbrain/metal2vulkan), both by Anees Iqbal. My part is the device of Hyper-V under it, the way of
the memory, the decoding of films and the faults I found on Intel and NVIDIA. Films are decoded with Direct3D 11 and
encoded with Direct3D 12, so there is no codec library in WSmacOS.

`WSmacOS.dll` is built from these two projects with my own changes: faster shaders, fewer copies of pictures, and fixes for how the
library treats the drivers of Windows and talks with macOS. All of them are in the open as patches in `third_party`. What I say
about speed is measured on an Arc 140V, a UHD 630 and a GTX 1650. The library is not as efficient yet as I want my software to be,
so expect many more changes there.

### WSBoot, my own boot loader

```mermaid
%%{init: {"flowchart": {"curve": "basis"}} }%%
flowchart LR
    classDef mac fill:#0b2a5c,stroke:#60a5fa,stroke-width:2px,color:#eff6ff
    classDef own fill:#0c4a6e,stroke:#38bdf8,stroke-width:2px,color:#f0f9ff
    classDef win fill:#1f2937,stroke:#9ca3af,stroke-width:1.5px,color:#f3f4f6

    DISK(["the disk of the Mac<br/>read without mounting it"]):::win --> PREP(["WSmacOS.exe<br/>links the drivers into<br/>Apple's kernel"]):::own
    PREP -->|"one file<br/>67 MB, 0.1 s"| BOOT(["WSBoot<br/>checks it, picks an address,<br/>leaves the firmware"]):::own
    BOOT -->|"0.13 s after<br/>power-on"| XNU(["Apple's kernel"]):::mac
```

A real computer can have any of thousands of mainboards. Hyper-V has exactly one, so everything that depends on the computer
can be decided on Windows, before the machine is even turned on. What is left for the firmware is small: WSBoot is my own
freestanding UEFI loader, without a library and without a C runtime. It starts Apple's kernel directly from what Windows has
prepared, and that covers the normal start, Recovery, the installer and updates. macOS can write to the boot disk, so
WSBoot and WSmacOS trust nothing on it: every length, offset and checksum is looked at first.

### Between Windows and macOS

```mermaid
%%{init: {"flowchart": {"curve": "basis", "nodeSpacing": 16, "rankSpacing": 90}} }%%
flowchart LR
    classDef mac fill:#0b2a5c,stroke:#60a5fa,stroke-width:2px,color:#eff6ff
    classDef own fill:#0c4a6e,stroke:#38bdf8,stroke-width:2px,color:#f0f9ff
    classDef win fill:#1f2937,stroke:#9ca3af,stroke-width:1.5px,color:#f3f4f6

    F(["folders of Windows"]):::win -->|"virtiofs"| MF(["My Shared Files"]):::mac
    MH(["your folder in macOS"]):::mac -->|"SMB"| L(["a drive letter in Explorer"]):::win
    CB(["clipboard of Windows"]):::win <-->|"text, pictures, files"| MCB(["clipboard of macOS"]):::mac
    CAM(["cameras · card readers<br/>USB devices"]):::win -->|"USB 3 controller"| MU(["Apple's USB drivers"]):::mac
    BT(["Bluetooth of Windows"]):::win <-->|"Bluetooth controller"| MB(["Apple's Bluetooth"]):::mac
    LO(["location of Windows"]):::win -->|"latitude, longitude"| ML(["Location Services"]):::mac
    T(["terminal of Windows"]):::win -->|"WSmacOS.exe shell"| SH(["commands of macOS"]):::mac
```

None of these needs a program that you install in macOS, and commands need no network and no SSH. For the windows of single
programs and for notifications WSmacOS puts a small helper of its own into macOS, `guest/WindowAgent.m`, in the folder
`/Library/Application Support/WSmacOS`. It has the right **Accessibility** there, because it moves windows and presses their buttons.

## Command line

Everything the window does has a command, and `WSmacOS.exe help` lists all of them.

| Command | What it does |
|---|---|
| `check` | says whether this computer can run macOS, and what is missing |
| `install --user jane --password -` | loads macOS from Apple and installs it, `-` reads the password from the input |
| `start`, `start --no-window`, `start --recovery` | starts macOS, with its window hidden until **Show macOS**, or its Recovery |
| `start --in-background` | starts macOS with nothing but the icon in the notification area |
| `stop` | asks macOS to turn off and returns when it is off |
| `shell sw_vers`, `shell --root "…"` | runs a command of macOS here, with its output and its exit code |
| `apps`, `open-app Safari`, `install-app Some.dmg` | the applications of macOS |
| `open-app --apart Safari` | the same, in a window of its own on the desktop of Windows |
| `cards`, `usb` | the graphics cards and the USB devices, and which of them macOS uses |
| `move D:\Mac`, `disk 400` | moves macOS to another folder, or lets it use more of the drive |
| `update --yes` | installs a newer WSmacOS |
| `report` | makes the ZIP file for a report |

## What is in this repository

```
src/                      WSmacOS.exe, C++23
  vmm/                    the virtual machine: Host Compute System, network, panics, the picture
  pci/  virtio/           PCI devices of my own, and the virtio kind that Apple has drivers for
  gpu/                    the graphics device, the choice of the card, the way to WSmacOS.dll
  boot/                   Apple's kernel with the drivers linked in, SMBIOS, the file for WSBoot
  image/                  VHDX, APFS, HFS+, DMG and packages, read without mounting them
  setup/                  installation, disks, updates of WSmacOS, removal
  share/  bridges/        shared folders, clipboard, the drive letter, the location
  usb/  bluetooth/        the USB 3 controller, cameras, card readers, the Bluetooth controller
  audio/  input/  net/    sound, keyboard and pointer, downloads
  guest/  apps/           commands in macOS through Apple's agent, the applications of macOS
  windows/                programs of macOS in windows of their own
  thumbnail/              WSmacOSThumb.dll: icons of files for macOS in Explorer
  gui/  app/  support/    the window, the command line, logs and settings
guest/                    the helper in macOS for these windows and for notifications
loader/                   WSBoot, the UEFI loader
boot/ACPI/                tables that describe the devices of Hyper-V to macOS
kext/                     SHA-256 for the kernel of macOS with the instructions of the processor, in assembly
installer/                texts of the Setup
third_party/              my patches to other projects, with their licences
build.ps1  build_msi.ps1  build the program, and the Setup with the ZIP
```

## Build

```
pwsh -File build.ps1
```

It finds Visual Studio with C++23 and the Windows SDK by itself, and builds `WSmacOS.exe` with the boot loader WSBoot inside.
`WSmacOS.dll`, the graphics library, and the drivers for macOS are not built by it. They come from the projects in
[THIRD-PARTY.md](THIRD-PARTY.md), which names their exact commits, with the patches in `third_party`, and go into `bin` beside
the program. `build_msi.ps1` makes the Setup from that folder.

## Questions and reports

- **Something does not work, or it works on a computer that is not in the list:**
  [open an issue](https://github.com/wesmar/WSmacOS/issues/new/choose) and drop the ZIP file of the report there.
- I make WSmacOS alone, on two laptops. Every report is read, and fixes come with the next version.

## Support

WSmacOS is free and stays free. A report from a computer I do not have helps most, above all from one with an AMD processor or
a Radeon. If you want to help with money, it pays for the certificate and for test hardware:

| Method | Details |
|---|---|
| PayPal | [paypal.me/ext1](https://paypal.me/ext1) |
| Revolut | [revolut.me/marekb92](https://revolut.me/marekb92) |
| BLIK, Poland | to phone number `607 440 283` |
| Bank transfer, PLN, mBank | `PL56 1140 2004 0000 3102 2774 6285`, BIC `BREXPLPWMBK` |
| Bank transfer, PLN, Revolut | `PL14 2910 0006 0000 0000 0283 2042`, BIC `REVOPL22` |
| Bank transfer, EUR or USD, Revolut | `LT39 3250 0407 9321 0075`, BIC `REVOLT21` |
| Bitcoin | `bc1qgl598mngyvjpy7wzl0umvnkknnfqdwfuz0k5ds` |

The recipient is Marek Wesołowski. The code for Bitcoin is at <https://kvc.pl/wsmacos#support>, and the **Donate** button of
WSmacOS opens the same page.

## Thanks

WSmacOS stands on the work of others: [reims-vgpu](https://github.com/steelbrain/reims-vgpu) by Anees Iqbal, which
brought Metal to virtual machines, [MacHyperVSupport](https://github.com/acidanthera/MacHyperVSupport) by Goldfish64,
[OSX-Hyper-V](https://github.com/Qonfused/OSX-Hyper-V) by Cory Bennett, and [Lilu](https://github.com/acidanthera/Lilu) and
[VirtualSMC](https://github.com/acidanthera/VirtualSMC) by vit9696 and Acidanthera. Their licences and my changes of their
code are in [THIRD-PARTY.md](THIRD-PARTY.md).

## macOS belongs to Apple

Nothing of Apple's is part of WSmacOS. Your computer loads macOS from Apple's servers, and Apple's licence agreement is
between you and Apple: it speaks of Apple-branded computers, so read it and decide whether you may use macOS this way.
WSmacOS is not made, approved or supported by Apple. macOS, Metal, Safari and Xcode are trademarks of Apple Inc.

## Licence

WSmacOS is released under the [MIT License](LICENSE.md). Parts of other projects keep their own licences, which are named in
[THIRD-PARTY.md](THIRD-PARTY.md).

© 2026 Marek Wesołowski - wesmar
